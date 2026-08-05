// SPDX-License-Identifier: MIT
// Interactive Brokers TWS API paper-trading client — the thin, socket half of the
// adapter. It connects to a LOCAL, already-logged-in TWS / IB Gateway (the operator runs
// it and holds the credentials; this code never sees a password), completes the API
// handshake, and reads the account list. It refuses to place any order unless the
// connected account is an IB PAPER account (identifier begins "DU"); a live account
// ("U...") is rejected fail-closed. This is the "real broker connection, no money"
// milestone — it validates the execution path, not any edge (the engine has none).
//
// The wire codec (ib_wire.hpp) is pure and unit-tested; this file is deliberately a thin
// I/O shell over it (POSIX sockets), so the untested surface is only the syscalls.
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "usfq/broker/ib_market_data.hpp"
#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_orders.hpp"
#include "usfq/broker/ib_positions.hpp"
#include "usfq/broker/ib_wire.hpp"
#include "usfq/core/types.hpp"

namespace usfq::broker::ib {

//! Latest top-of-book for one subscription (tickerId). Prices are in the engine's 1e-9 raw
//! scale (parsed from the broker's decimal strings); sizes are integer contracts. A quote
//! becomes usable once both sides are present. `data_type` records what the server said it
//! is serving (1=real-time, 3=delayed), so a caller can label a delayed feed honestly.
struct LiveQuote {
  Price bid_px{kNullPrice};
  Price ask_px{kNullPrice};
  Qty bid_sz{};
  Qty ask_sz{};
  int data_type{};       // from marketDataType(58); 0 until the server reports it
  bool has_bid{false};
  bool has_ask{false};

  [[nodiscard]] bool two_sided() const noexcept {
    return has_bid && has_ask && bid_px != kNullPrice && ask_px != kNullPrice &&
           bid_sz > 0 && ask_sz > 0;
  }
};

//! An IB paper account identifier begins "DU" (demo); live accounts begin "U"/"F"/etc.
//! This is the authoritative paper gate — stronger than trusting a socket port number.
[[nodiscard]] inline bool is_paper_account(std::string_view account) noexcept {
  return account.size() >= 2 && account[0] == 'D' && account[1] == 'U';
}

//! One inbound error/info line from TWS (msgId 4). Most are informational (codes 21xx).
struct ServerMessage {
  int id{};
  int code{};
  std::string text{};
};

//! Latest status of one order (from msgId 3 OrderStatus). Strings kept raw off the wire.
struct OrderState {
  std::string status{};      // e.g. "PreSubmitted", "Submitted", "Filled", "Cancelled"
  std::string filled{};      // filled quantity
  std::string avg_price{};   // average fill price
};

//! One execution report (from msgId 11 ExecutionData).
struct ExecReport {
  long long order_id{};
  std::string local_symbol{};
  std::string side{};        // "BOT" / "SLD"
  std::string shares{};
  std::string price{};
  std::string exec_id{};
};

// A minimal, synchronous IB API client for a single paper order round-trip. Not
// thread-safe; drive it from one thread. All reads honor a receive timeout so a probe
// never blocks forever.
class IbPaperClient {
 public:
  ~IbPaperClient() { disconnect(); }

  enum class Status : std::uint8_t {
    Ok = 0,
    SocketError,
    ConnectRefused,
    HandshakeFailed,
    Timeout,
    NotPaperAccount,
  };

  [[nodiscard]] int server_version() const noexcept { return server_version_; }
  [[nodiscard]] const std::string& connection_time() const noexcept {
    return connection_time_;
  }
  [[nodiscard]] const std::vector<std::string>& accounts() const noexcept {
    return accounts_;
  }
  [[nodiscard]] const std::vector<ServerMessage>& messages() const noexcept {
    return messages_;
  }
  [[nodiscard]] std::optional<long long> next_valid_id() const noexcept {
    return next_valid_id_;
  }
  [[nodiscard]] bool connected() const noexcept { return fd_ >= 0; }
  //! True once the peer closed the stream (recv returned 0) — the daemon reconnects on this.
  [[nodiscard]] bool stream_closed() const noexcept { return buffer_closed_; }

  //! True only if EVERY reported account is a paper account (and at least one exists).
  [[nodiscard]] bool all_accounts_paper() const noexcept {
    if (accounts_.empty()) return false;
    for (const std::string& a : accounts_) {
      if (!is_paper_account(a)) return false;
    }
    return true;
  }

  // Connect to a local TWS/Gateway and complete the API handshake, returning once the
  // account list and a next order id are known. A freshly accepted Gateway connection
  // occasionally resets or stays silent (especially under rapid reconnects), so this
  // retries the whole handshake on a clean socket up to `attempts` times with a short
  // backoff — the reliable fix, since a fresh connection almost always succeeds.
  Status connect(const char* host, std::uint16_t port, int client_id,
                 int recv_timeout_ms = 1000, int drain_ms = 5000, int attempts = 4) {
    Status last = Status::Timeout;
    for (int attempt = 0; attempt < attempts; ++attempt) {
      last = connect_once(host, port, client_id, recv_timeout_ms, drain_ms);
      if (last == Status::Ok && !accounts_.empty() && next_valid_id_.has_value()) {
        return Status::Ok;
      }
      disconnect();
      if (attempt + 1 < attempts) ::usleep(400 * 1000);  // 400ms backoff between tries
    }
    return last == Status::Ok ? Status::Timeout : last;  // Ok-but-no-account -> Timeout
  }

  void disconnect() {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  // Place one outright order. Fail-closed: refuses unless every connected account is a
  // paper (DU*) account. Returns false if not sent (non-paper, or a socket error).
  [[nodiscard]] bool place_order(const OrderRequest& request) {
    if (!all_accounts_paper()) return false;
    return send_encoded(encode_place_order_fields(request));
  }

  [[nodiscard]] bool cancel_order(long long order_id) {
    return send_encoded(encode_cancel_order_fields(order_id));
  }

  // --- Market data (top-of-book) ---------------------------------------------------------
  // Select the data mode for subsequent subscriptions. A paper account without a real-time
  // CME subscription is served Delayed (15-minute) data; the server confirms the actual
  // mode via marketDataType(58), surfaced in LiveQuote::data_type.
  [[nodiscard]] bool set_market_data_type(MarketDataType type) {
    return send_encoded(encode_req_market_data_type(type));
  }

  // Subscribe to streaming top-of-book for one contract. Ticks arrive on drain()/poll and
  // update quote(ticker_id). Prices are parsed into the engine's 1e-9 raw scale.
  [[nodiscard]] bool req_mkt_data(const MktDataRequest& request) {
    quotes_[request.ticker_id];  // ensure an entry exists even before the first tick
    return send_encoded(encode_req_mkt_data(request));
  }

  [[nodiscard]] bool cancel_mkt_data(long long ticker_id) {
    return send_encoded(encode_cancel_mkt_data(ticker_id));
  }

  //! Latest top-of-book for a subscription, or nullptr if never subscribed.
  [[nodiscard]] const LiveQuote* quote(long long ticker_id) const noexcept {
    const auto it = quotes_.find(ticker_id);
    return it == quotes_.end() ? nullptr : &it->second;
  }

  // --- Account positions (broker truth, for reconciliation) ------------------------------
  //! Ask the broker for every open position. Rows arrive on drain()/poll, then positions_ready.
  [[nodiscard]] bool req_positions() {
    broker_positions_.clear();
    positions_ready_ = false;
    return send_encoded(encode_req_positions());
  }
  [[nodiscard]] bool cancel_positions() { return send_encoded(encode_cancel_positions()); }

  //! Read/dispatch frames until the position snapshot completes (POSITION_END) or timeout.
  [[nodiscard]] bool wait_positions(int timeout_ms) {
    const long long deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
      const auto frame = read_one_frame();
      if (frame.has_value()) dispatch(*frame);
      else if (buffer_closed_) return false;
      if (positions_ready_) return true;
    }
    return positions_ready_;
  }

  [[nodiscard]] bool positions_ready() const noexcept { return positions_ready_; }
  [[nodiscard]] const std::vector<BrokerPosition>& broker_positions() const noexcept {
    return broker_positions_;
  }
  //! Net signed contracts held for a symbol whose reported expiry begins `month` (0 if none).
  [[nodiscard]] long long broker_position(std::string_view symbol,
                                          std::string_view month) const noexcept {
    long long total = 0;
    for (const BrokerPosition& p : broker_positions_) {
      if (p.symbol == symbol && month_matches(month, p.last_trade)) total += p.position;
    }
    return total;
  }

  // Read/dispatch inbound frames until order `order_id` reaches `target` status or
  // `timeout_ms` elapses. Returns true if the target status was seen.
  [[nodiscard]] bool wait_order_status(long long order_id, std::string_view target,
                                       int timeout_ms) {
    const long long deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
      const auto frame = read_one_frame();
      if (frame.has_value()) {
        dispatch(*frame);
      } else if (buffer_closed_) {
        return false;
      }
      const auto it = orders_.find(order_id);
      if (it != orders_.end() && it->second.status == target) return true;
    }
    return false;
  }

  [[nodiscard]] const OrderState* order_state(long long order_id) const noexcept {
    const auto it = orders_.find(order_id);
    return it == orders_.end() ? nullptr : &it->second;
  }
  [[nodiscard]] const std::vector<ExecReport>& executions() const noexcept {
    return execs_;
  }

  // Read and dispatch inbound frames for up to `ms` milliseconds (each recv also bounded
  // by the socket timeout). Populates accounts_/next_valid_id_/messages_.
  void drain(int ms) {
    const long long deadline = now_ms() + ms;
    while (now_ms() < deadline) {
      const auto frame = read_one_frame();
      if (!frame.has_value()) {
        if (buffer_closed_) break;
        continue;  // timeout tick; keep waiting until the deadline
      }
      dispatch(*frame);
    }
  }

 private:
  // One handshake attempt on a fresh socket. Resets per-connection state, connects,
  // exchanges the version handshake + START_API, and reads the initial burst (managed
  // accounts, next valid id, connect-status messages) until both are known or `drain_ms`.
  Status connect_once(const char* host, std::uint16_t port, int client_id,
                      int recv_timeout_ms, int drain_ms) {
    disconnect();
    buf_.clear();
    buffer_closed_ = false;
    accounts_.clear();
    next_valid_id_.reset();
    messages_.clear();
    server_version_ = 0;
    connection_time_.clear();

    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return Status::SocketError;

    timeval tv{};
    tv.tv_sec = recv_timeout_ms / 1000;
    tv.tv_usec = (recv_timeout_ms % 1000) * 1000;
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host, &addr.sin_addr) != 1) return Status::SocketError;
    if (::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      return Status::ConnectRefused;
    }

    // Handshake: "API\0" then the framed version range.
    if (!send_all(api_prefix()) || !send_all(frame(version_payload()))) {
      return Status::SocketError;
    }
    // Server's first frame: {serverVersion, connectionTime}.
    const auto hello = read_one_frame();
    if (!hello.has_value() || hello->fields.empty()) return Status::HandshakeFailed;
    server_version_ = to_int(hello->fields[0]);
    if (hello->fields.size() >= 2) connection_time_ = std::string(hello->fields[1]);
    if (server_version_ <= 0) return Status::HandshakeFailed;

    // START_API: msgId 71, version 2, clientId, optionalCapabilities "". The server then
    // pushes managed accounts and the next valid id on its own — do NOT also send explicit
    // reqManagedAccts/reqIds here: at this negotiated version the server resets the
    // connection on those, which is what made early connects flaky.
    const std::string cid = std::to_string(client_id);
    const std::array<std::string_view, 4> start{"71", "2", cid, ""};
    if (!send_all(frame_fields(start))) return Status::SocketError;

    const long long deadline = now_ms() + drain_ms;
    while (now_ms() < deadline) {
      const auto frame = read_one_frame();
      if (frame.has_value()) {
        dispatch(*frame);
      } else if (buffer_closed_) {
        break;
      }
      if (!accounts_.empty() && next_valid_id_.has_value()) break;
    }
    return Status::Ok;
  }

  void dispatch(const Frame& f) {
    if (f.fields.empty()) return;
    const int msg = to_int(f.fields[0]);
    switch (static_cast<Incoming>(msg)) {
      case Incoming::TickPrice:
        // v6: {1, version, tickerId, tickType, price, size, attrMask}. The price tick also
        // carries the size for that side, so one message updates both price and size.
        if (f.fields.size() >= 6) {
          apply_tick_price(to_ll(f.fields[2]), to_int(f.fields[3]), f.fields[4],
                           f.fields.size() >= 6 ? to_ll(f.fields[5]) : 0);
        }
        break;
      case Incoming::TickSize:
        // v6: {2, version, tickerId, tickType, size}.
        if (f.fields.size() >= 5) {
          apply_tick_size(to_ll(f.fields[2]), to_int(f.fields[3]), to_ll(f.fields[4]));
        }
        break;
      case Incoming::MarketDataType:
        // {58, version, reqId, marketDataType} — 1=real-time, 3=delayed.
        if (f.fields.size() >= 4) {
          quotes_[to_ll(f.fields[2])].data_type = to_int(f.fields[3]);
        }
        break;
      case Incoming::Position: {
        // {61, version, account, conId, symbol, secType, lastTrade, ..., position, avgCost}.
        BrokerPosition row;
        if (parse_position_fields(
                std::span<const std::string_view>{f.fields.data(), f.fields.size()}, row)) {
          broker_positions_.push_back(std::move(row));
        }
        break;
      }
      case Incoming::PositionEnd:
        positions_ready_ = true;
        break;
      case Incoming::ManagedAccts:
        // {15, version, "DU111,DU222"} — comma-separated.
        if (f.fields.size() >= 3) set_accounts(f.fields[2]);
        break;
      case Incoming::NextValidId:
        if (f.fields.size() >= 3) next_valid_id_ = to_int(f.fields[2]);
        break;
      case Incoming::ErrMsg:
        // {4, version, id, code, msg, (advancedOrderRejectJson?)}.
        if (f.fields.size() >= 5) {
          messages_.push_back(ServerMessage{to_int(f.fields[2]), to_int(f.fields[3]),
                                            std::string(f.fields[4])});
        }
        break;
      case Incoming::OrderStatus:
        // v157: {3, orderId, status, filled, remaining, avgFillPrice, ...}.
        if (f.fields.size() >= 6) {
          OrderState& st = orders_[to_ll(f.fields[1])];
          st.status = std::string(f.fields[2]);
          st.filled = std::string(f.fields[3]);
          st.avg_price = std::string(f.fields[5]);
        }
        break;
      case Incoming::ExecutionData:
        // v157: {11, reqId, orderId, conId, symbol, secType, lastTrade, strike, right,
        //        multiplier, exchange, currency, localSymbol, tradingClass, execId, time,
        //        acct, exchange, side, shares, price, ...}.
        if (f.fields.size() >= 21) {
          execs_.push_back(ExecReport{to_ll(f.fields[2]), std::string(f.fields[12]),
                                      std::string(f.fields[18]), std::string(f.fields[19]),
                                      std::string(f.fields[20]), std::string(f.fields[14])});
        }
        break;
      default:
        break;
    }
  }

  // Apply a tickPrice: the price string parses into 1e-9 raw (no tick rounding here); a
  // non-positive price is IB's "no data yet" sentinel and is ignored. The size that rides
  // with a price tick updates that side's size too.
  void apply_tick_price(long long ticker_id, int tick_type, std::string_view price,
                        long long size) {
    const TickField field = classify_tick(tick_type);
    if (field != TickField::BidPrice && field != TickField::AskPrice) return;
    const Price raw = ib_price_raw_from_string(price, 0);
    if (raw == kNullPrice || raw <= 0) return;
    LiveQuote& q = quotes_[ticker_id];
    if (field == TickField::BidPrice) {
      q.bid_px = raw;
      q.has_bid = true;
      if (size > 0) q.bid_sz = static_cast<Qty>(size);
    } else {
      q.ask_px = raw;
      q.has_ask = true;
      if (size > 0) q.ask_sz = static_cast<Qty>(size);
    }
  }

  void apply_tick_size(long long ticker_id, int tick_type, long long size) {
    const TickField field = classify_tick(tick_type);
    if (size <= 0) return;
    LiveQuote& q = quotes_[ticker_id];
    if (field == TickField::BidSize) q.bid_sz = static_cast<Qty>(size);
    else if (field == TickField::AskSize) q.ask_sz = static_cast<Qty>(size);
  }

  void set_accounts(std::string_view csv) {
    accounts_.clear();
    std::size_t start = 0;
    while (start <= csv.size()) {
      const std::size_t comma = csv.find(',', start);
      const std::size_t end = comma == std::string_view::npos ? csv.size() : comma;
      if (end > start) accounts_.emplace_back(csv.substr(start, end - start));
      if (comma == std::string_view::npos) break;
      start = comma + 1;
    }
  }

  // Read exactly one frame, buffering partial bytes across calls. Returns nullopt on a
  // recv timeout (no full frame yet) or a closed connection (sets buffer_closed_).
  //
  // The returned Frame's field views alias a STABLE member buffer (frame_bytes_), NOT buf_:
  // parse_frame's views point into whatever span it parsed, so if they aliased buf_ the
  // erase() below would shift bytes out from under them and corrupt the frame whenever more
  // than one message is buffered at once (high-frequency ticks). Copying the consumed bytes
  // into frame_bytes_ and re-parsing there keeps the views valid until the next read.
  std::optional<Frame> read_one_frame() {
    for (;;) {
      if (auto f = parse_frame(std::span<const char>{buf_.data(), buf_.size()})) {
        const std::size_t consumed = f->consumed;
        frame_bytes_.assign(buf_.begin(),
                            buf_.begin() + static_cast<std::ptrdiff_t>(consumed));
        buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(consumed));
        return parse_frame(std::span<const char>{frame_bytes_.data(), frame_bytes_.size()});
      }
      char chunk[4096];
      const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), 0);
      if (n > 0) {
        buf_.insert(buf_.end(), chunk, chunk + n);
        continue;
      }
      if (n == 0) {
        buffer_closed_ = true;
        return std::nullopt;
      }
      // n < 0
      if (errno == EAGAIN || errno == EWOULDBLOCK) return std::nullopt;  // timeout
      buffer_closed_ = true;
      return std::nullopt;
    }
  }

  [[nodiscard]] bool send_encoded(const std::vector<std::string>& fields) const {
    std::vector<std::string_view> views(fields.begin(), fields.end());
    return send_all(frame_fields(
        std::span<const std::string_view>{views.data(), views.size()}));
  }

  [[nodiscard]] bool send_all(const std::string& bytes) const {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
      const ssize_t n = ::send(fd_, bytes.data() + sent, bytes.size() - sent, 0);
      if (n <= 0) return false;
      sent += static_cast<std::size_t>(n);
    }
    return true;
  }

  [[nodiscard]] static int to_int(std::string_view s) noexcept {
    int v = 0;
    bool neg = false;
    std::size_t i = 0;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
      neg = s[i] == '-';
      ++i;
    }
    for (; i < s.size(); ++i) {
      if (s[i] < '0' || s[i] > '9') break;
      v = v * 10 + (s[i] - '0');
    }
    return neg ? -v : v;
  }

  [[nodiscard]] static long long to_ll(std::string_view s) noexcept {
    long long v = 0;
    bool neg = false;
    std::size_t i = 0;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
      neg = s[i] == '-';
      ++i;
    }
    for (; i < s.size(); ++i) {
      if (s[i] < '0' || s[i] > '9') break;
      v = v * 10 + (s[i] - '0');
    }
    return neg ? -v : v;
  }

  [[nodiscard]] static long long now_ms() noexcept {
    timeval tv{};
    ::gettimeofday(&tv, nullptr);
    return static_cast<long long>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
  }

  int fd_{-1};
  int server_version_{0};
  std::string connection_time_{};
  std::vector<char> buf_{};
  std::vector<char> frame_bytes_{};  // stable backing store for the last parsed frame's views
  bool buffer_closed_{false};
  std::vector<std::string> accounts_{};
  std::vector<ServerMessage> messages_{};
  std::optional<long long> next_valid_id_{};
  std::map<long long, OrderState> orders_{};
  std::vector<ExecReport> execs_{};
  std::map<long long, LiveQuote> quotes_{};
  std::vector<BrokerPosition> broker_positions_{};
  bool positions_ready_{false};
};

}  // namespace usfq::broker::ib
