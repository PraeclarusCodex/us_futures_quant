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
usfq_add_test(leg_unwind_test tests/leg_unwind_test.cpp)
usfq_add_test(replay_engine_test tests/replay_engine_test.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sample_mbo.csv")
if(USFQ_WITH_DATABENTO)
  usfq_add_test(databento_mapper_test tests/databento_mapper_test.cpp)
endif()
