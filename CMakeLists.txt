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

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Core: header-only for now (types, lock-free ring, ...). Grows into src/ later.
# ---------------------------------------------------------------------------
add_library(usfq_core INTERFACE)
target_include_directories(usfq_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(usfq_core INTERFACE Threads::Threads)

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
  add_test(NAME ${name} COMMAND ${name})
endfunction()

usfq_add_test(smoke_core tests/smoke_core.cpp)
