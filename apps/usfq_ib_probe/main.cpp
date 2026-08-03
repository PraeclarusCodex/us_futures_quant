// SPDX-License-Identifier: MIT
// IB paper-connection probe. Connects to a LOCAL, already-running TWS / IB Gateway that
// the operator has logged into (this program never sees a password), completes the API
// handshake, and reports the server version, the connected accounts, and whether they
// are IB PAPER accounts (identifier begins "DU"). It places NO order — it is the
// "connect to a real broker, no money" checkpoint that must pass before any order flow.
//
// Usage:
//   usfq_ib_probe [--host 127.0.0.1] [--port 7497] [--client-id 0]
// Default port 7497 is paper TWS; paper IB Gateway is 4002. Live ports (7496/4001) are
// accepted by the socket but the probe will report a NON-paper account and warn loudly;
// the order path (a later step) refuses to trade anything but a DU* account.
//
// Exit codes: 0 connected to a paper account; 64 usage; 65 connect/handshake failure;
// 66 connected but the account is NOT paper (fail-closed warning).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "usfq/broker/ib_paper_client.hpp"

namespace {

const char* status_name(usfq::broker::ib::IbPaperClient::Status s) {
  using S = usfq::broker::ib::IbPaperClient::Status;
  switch (s) {
    case S::Ok: return "ok";
    case S::SocketError: return "socket_error";
    case S::ConnectRefused: return "connect_refused";
    case S::HandshakeFailed: return "handshake_failed";
    case S::Timeout: return "timeout";
    case S::NotPaperAccount: return "not_paper_account";
  }
  return "unknown";
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  std::uint16_t port = 7497;  // paper TWS default; paper Gateway is 4002
  int client_id = 0;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    auto next = [&](const char* name) -> const char* {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "missing value for %s\n", name);
        std::exit(64);
      }
      return argv[++i];
    };
    if (arg == "--host") {
      host = next("--host");
    } else if (arg == "--port") {
      port = static_cast<std::uint16_t>(std::strtoul(next("--port"), nullptr, 10));
    } else if (arg == "--client-id") {
      client_id = static_cast<int>(std::strtol(next("--client-id"), nullptr, 10));
    } else {
      std::fprintf(stderr,
                   "usage: %s [--host H] [--port P] [--client-id N]\n", argv[0]);
      return 64;
    }
  }

  usfq::broker::ib::IbPaperClient client;
  const auto status = client.connect(host.c_str(), port, client_id);
  if (status != usfq::broker::ib::IbPaperClient::Status::Ok) {
    std::fprintf(stderr,
                 "connect failed: %s (host=%s port=%u). Is TWS/IB Gateway running with "
                 "the API enabled and 127.0.0.1 trusted?\n",
                 status_name(status), host.c_str(), static_cast<unsigned>(port));
    return 65;
  }

  const bool paper = client.all_accounts_paper();
  std::printf("{\"host\":\"%s\",\"port\":%u,\"server_version\":%d,"
              "\"connection_time\":\"%s\",\"accounts\":[",
              host.c_str(), static_cast<unsigned>(port), client.server_version(),
              client.connection_time().c_str());
  bool first = true;
  for (const std::string& a : client.accounts()) {
    std::printf("%s\"%s\"", first ? "" : ",", a.c_str());
    first = false;
  }
  std::printf("],\"all_accounts_paper\":%s,\"next_valid_id\":%lld,\"messages\":[",
              paper ? "true" : "false",
              client.next_valid_id().has_value() ? *client.next_valid_id() : -1);
  first = true;
  for (const auto& m : client.messages()) {
    std::printf("%s{\"id\":%d,\"code\":%d,\"text\":\"%s\"}", first ? "" : ",", m.id,
                m.code, m.text.c_str());
    first = false;
  }
  std::printf("]}\n");

  if (client.accounts().empty()) {
    std::fprintf(stderr,
                 "connected (server v%d) but no managed account was reported — is the "
                 "Gateway fully logged in?\n",
                 client.server_version());
    return 65;
  }
  if (!paper) {
    std::fprintf(stderr,
                 "REFUSING to treat this as tradeable: a non-paper account is connected. "
                 "This adapter trades ONLY paper (DU*) accounts.\n");
    return 66;
  }
  std::fprintf(stderr, "OK: paper account connected. No order was placed.\n");
  return 0;
}
