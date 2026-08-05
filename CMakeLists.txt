cmake_minimum_required(VERSION 3.20)
project(usfq VERSION 0.1.0 LANGUAGES CXX
        DESCRIPTION "US Futures Quant — HFT-quality C++20 trading engine")

# ---------------------------------------------------------------------------
# Standard & flags. HFT code: modern C++, warnings-as-signal, optimized by default.
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_library(usfq_warnings INTERFACE)
target_compile_options(usfq_warnings INTERFACE -Wall -Wextra -Wpedantic)

option(USFQ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(USFQ_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(USFQ_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(USFQ_WITH_DATABENTO "Build the official Databento DBN replay adapter" OFF)
set(USFQ_DATABENTO_SOURCE_DIR "" CACHE PATH
    "Optional path to a databento-cpp checkout; otherwise use find_package")
if(USFQ_WARNINGS_AS_ERRORS)
  target_compile_options(usfq_warnings INTERFACE -Werror)
endif()
if(USFQ_ENABLE_SANITIZERS AND USFQ_ENABLE_TSAN)
  message(FATAL_ERROR "ASan/UBSan and TSan require separate build directories")
endif()
if(USFQ_ENABLE_SANITIZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "Sanitizers are only configured for Clang and GCC")
  endif()
  target_compile_options(usfq_warnings INTERFACE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(usfq_warnings INTERFACE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()
if(USFQ_ENABLE_TSAN)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "ThreadSanitizer is only configured for Clang and GCC")
  endif()
  target_compile_options(usfq_warnings INTERFACE
    -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(usfq_warnings INTERFACE
    -fsanitize=thread -fno-omit-frame-pointer)
endif()

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Core: header-only for now (types, lock-free ring, ...). Grows into src/ later.
# ---------------------------------------------------------------------------
add_library(usfq_core
  src/config/runtime_config.cpp
  src/exec/client_id_store.cpp
  src/md/csv_replay_feed.cpp
)
target_include_directories(usfq_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(usfq_core PUBLIC Threads::Threads)
target_link_libraries(usfq_core PRIVATE usfq_warnings)
if(USFQ_WITH_DATABENTO)
  if(USFQ_DATABENTO_SOURCE_DIR)
    add_subdirectory("${USFQ_DATABENTO_SOURCE_DIR}"
                     "${CMAKE_BINARY_DIR}/databento" EXCLUDE_FROM_ALL)
  else()
    find_package(databento CONFIG REQUIRED)
  endif()
  target_sources(usfq_core PRIVATE src/md/dbn_replay_feed.cpp)
  target_link_libraries(usfq_core PUBLIC databento::databento)
  target_compile_definitions(usfq_core PUBLIC USFQ_WITH_DATABENTO=1)
endif()

add_executable(usfq_replay apps/usfq_replay/main.cpp)
target_link_libraries(usfq_replay PRIVATE usfq_core usfq_warnings)

add_executable(usfq_bench apps/usfq_bench/main.cpp)
target_link_libraries(usfq_bench PRIVATE usfq_core usfq_warnings)

add_executable(usfq_contract_ref apps/usfq_contract_ref/main.cpp)
target_link_libraries(usfq_contract_ref PRIVATE usfq_core usfq_warnings)

# IB paper-trading probe: connects to a LOCAL, operator-run TWS/Gateway (no credentials
# handled here) and confirms a paper (DU*) account. No market-data dependency.
add_executable(usfq_ib_probe apps/usfq_ib_probe/main.cpp)
target_link_libraries(usfq_ib_probe PRIVATE usfq_core usfq_warnings)

# In-repo C++ single paper order round trip (no Python) — uses the ib_orders encoder.
add_executable(usfq_ib_order apps/usfq_ib_order/main.cpp)
target_link_libraries(usfq_ib_order PRIVATE usfq_core usfq_warnings)

# Route an ENGINE order (usfq::exec::OrderRequest) to the live paper broker via the
# DU*-gated live sink — the "wire the IB adapter into the engine" milestone. No market data.
add_executable(usfq_ib_route apps/usfq_ib_route/main.cpp)
target_link_libraries(usfq_ib_route PRIVATE usfq_core usfq_warnings)

# Feed the engine's strategy a LIVE (paper) top-of-book feed: subscribe near/far months,
# drive CalendarSpreadStrategy + RiskGateway on the live quotes. Dry-run by default.
add_executable(usfq_ib_feed apps/usfq_ib_feed/main.cpp)
target_link_libraries(usfq_ib_feed PRIVATE usfq_core usfq_warnings)

# Continuous PAPER trading daemon: always-on loop with reconnect, kill switches, flatten-on-
# exit, and structured logging. Infrastructure only (no edge — verdict NO-TRADE).
add_executable(usfq_ib_daemon apps/usfq_ib_daemon/main.cpp)
target_link_libraries(usfq_ib_daemon PRIVATE usfq_core usfq_warnings)

if(USFQ_WITH_DATABENTO)
  add_executable(usfq_databento_batch apps/usfq_databento_batch/main.cpp)
  target_link_libraries(usfq_databento_batch PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_dbn_inspect apps/usfq_dbn_inspect/main.cpp)
  target_link_libraries(usfq_dbn_inspect PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_context_report apps/usfq_context_report/main.cpp)
  target_link_libraries(usfq_context_report PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_research apps/usfq_research/main.cpp)
  target_link_libraries(usfq_research PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_micro apps/usfq_micro/main.cpp)
  target_link_libraries(usfq_micro PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_pairs apps/usfq_pairs/main.cpp)
  target_link_libraries(usfq_pairs PRIVATE usfq_core usfq_warnings)

  add_executable(usfq_maker apps/usfq_maker/main.cpp)
  target_link_libraries(usfq_maker PRIVATE usfq_core usfq_warnings)
endif()

# ---------------------------------------------------------------------------
# Tests. DELIBERATELY dependency-free (no GoogleTest / FetchContent): every test
# is a self-contained binary that compiles with just the toolchain. This keeps the
# build light and fast — no network fetch, no configure storm — which matters on
# constrained machines and in CI. A framework can be added later if a suite needs it.
# ---------------------------------------------------------------------------
enable_testing()

function(usfq_add_test name path)
  add_executable(${name} ${path})
  target_link_libraries(${name} PRIVATE usfq_core usfq_warnings)
  add_test(NAME ${name} COMMAND ${name} ${ARGN})
endfunction()

usfq_add_test(smoke_core tests/smoke_core.cpp)
usfq_add_test(market_data_test tests/market_data_test.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sample_mbo.csv")
usfq_add_test(mbo_book_test tests/mbo_book_test.cpp)
usfq_add_test(mbo_book_property_test tests/mbo_book_property_test.cpp)
usfq_add_test(core_primitives_test tests/core_primitives_test.cpp)
usfq_add_test(runtime_config_test tests/runtime_config_test.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/config/paper.conf")
usfq_add_test(risk_oms_test tests/risk_oms_test.cpp)
usfq_add_test(client_id_store_test tests/client_id_store_test.cpp)
usfq_add_test(simulated_oms_test tests/simulated_oms_test.cpp)
usfq_add_test(passive_queue_test tests/passive_queue_test.cpp)
usfq_add_test(maker_fill_test tests/maker_fill_test.cpp)
usfq_add_test(maker_probe_test tests/maker_probe_test.cpp)
usfq_add_test(ib_wire_test tests/ib_wire_test.cpp)
usfq_add_test(ib_orders_test tests/ib_orders_test.cpp)
usfq_add_test(ib_order_bridge_test tests/ib_order_bridge_test.cpp)
usfq_add_test(ib_market_data_test tests/ib_market_data_test.cpp)
usfq_add_test(ib_positions_test tests/ib_positions_test.cpp)
usfq_add_test(live_spread_loop_test tests/live_spread_loop_test.cpp)
usfq_add_test(paper_session_test tests/paper_session_test.cpp)
usfq_add_test(paper_trading_loop_test tests/paper_trading_loop_test.cpp)
usfq_add_test(latency_model_test tests/latency_model_test.cpp)
usfq_add_test(leg_unwind_test tests/leg_unwind_test.cpp)
usfq_add_test(replay_engine_test tests/replay_engine_test.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sample_mbo.csv")
usfq_add_test(technical_context_test tests/technical_context_test.cpp)
usfq_add_test(microstructure_test tests/microstructure_test.cpp)
usfq_add_test(long_setup_test tests/long_setup_test.cpp)
usfq_add_test(forward_diagnostic_test tests/forward_diagnostic_test.cpp)
usfq_add_test(session_clock_test tests/session_clock_test.cpp)
usfq_add_test(walk_forward_test tests/walk_forward_test.cpp)
usfq_add_test(instrument_ref_test tests/instrument_ref_test.cpp)
usfq_add_test(multiple_testing_test tests/multiple_testing_test.cpp)
usfq_add_test(ref_risk_limits_test tests/ref_risk_limits_test.cpp)
usfq_add_test(performance_metrics_test tests/performance_metrics_test.cpp)
usfq_add_test(roll_adjust_test tests/roll_adjust_test.cpp)
usfq_add_test(parameter_stability_test tests/parameter_stability_test.cpp)
usfq_add_test(strategy_backtest_test tests/strategy_backtest_test.cpp)
if(USFQ_WITH_DATABENTO)
  usfq_add_test(databento_mapper_test tests/databento_mapper_test.cpp)
  usfq_add_test(dbn_merged_replay_test tests/dbn_merged_replay_test.cpp)
endif()
