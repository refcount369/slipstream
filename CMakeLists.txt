cmake_minimum_required(VERSION 3.25)
project(slipstream LANGUAGES CXX)

# ---- toolchain: LLVM --------------------------------------------------------
# Clang is required: libFuzzer (-fsanitize=fuzzer) and clang-tidy are LLVM-only.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "slipstream builds with Clang/LLVM; got ${CMAKE_CXX_COMPILER_ID}. "
                      "Use a preset, or pass -DCMAKE_CXX_COMPILER=clang++")
endif()

# ---- language ---------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)          # -std=c++23, not -std=gnu++23
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # compile_commands.json for clangd / clang-tidy

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# ---- options ----------------------------------------------------------------
option(SLIPSTREAM_WERROR      "Treat warnings as errors"                       ON)
option(SLIPSTREAM_SANITIZE    "Build with ASan + UBSan"                        OFF)
option(SLIPSTREAM_LIBCXX      "Use LLVM libc++ (same std library as macOS)"   OFF)
option(SLIPSTREAM_CLANG_TIDY  "Run clang-tidy on our sources while compiling" OFF)
option(SLIPSTREAM_BUILD_TESTS "Build unit tests"                               ON)
option(SLIPSTREAM_BUILD_FUZZ  "Build libFuzzer targets"                        OFF)

# libc++ must apply to everything, googletest included: mixing libc++ and
# libstdc++ objects in one binary fails at link time or worse.
if(SLIPSTREAM_LIBCXX)
  add_compile_options(-stdlib=libc++)
  add_link_options(-stdlib=libc++)
  # an installed GTest was built against libstdc++, so always build our own
  set(FETCHCONTENT_TRY_FIND_PACKAGE_MODE NEVER)
endif()

if(SLIPSTREAM_CLANG_TIDY)
  find_program(CLANG_TIDY_EXE NAMES clang-tidy clang-tidy-18 REQUIRED)
endif()

# ---- warnings: applied to our targets only, never to googletest -------------
add_library(slipstream_warnings INTERFACE)
target_compile_options(slipstream_warnings INTERFACE
  -Wall -Wextra -Wpedantic
  -Wconversion -Wsign-conversion   # signed/unsigned and narrowing mixes
  -Wshadow
  -Wold-style-cast
  -Wcast-align
  -Wnon-virtual-dtor
  -Wnull-dereference
  -Wdouble-promotion               # no floats should appear at all
  -Wimplicit-fallthrough           # a switch case missing its break
  $<$<BOOL:${SLIPSTREAM_WERROR}>:-Werror>
)

# ---- sanitizers -------------------------------------------------------------
add_library(slipstream_sanitizers INTERFACE)
if(SLIPSTREAM_SANITIZE)
  set(_san -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_compile_options(slipstream_sanitizers INTERFACE ${_san})
  target_link_options(slipstream_sanitizers INTERFACE ${_san})
endif()

# Applies warnings, sanitizers and clang-tidy to one of our own targets.
function(slipstream_target target)
  target_link_libraries(${target} PRIVATE slipstream_warnings)
  if(SLIPSTREAM_CLANG_TIDY)
    set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "${CLANG_TIDY_EXE}")
  endif()
endfunction()

# ---- libraries --------------------------------------------------------------
# Sources are listed by hand, not globbed: CMake can't see new files from a
# glob until you re-run configure, and an explicit list shows up in diffs.

# wire format: no sockets, no I/O
add_library(slipstream_codec STATIC
  src/codec/frame_parser.cpp
)
target_include_directories(slipstream_codec PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(slipstream_codec PUBLIC slipstream_sanitizers)  # reaches every executable
slipstream_target(slipstream_codec)

# exact decimal parsing, 128-bit helpers
add_library(slipstream_core STATIC
  src/core/decimal.cpp
)
target_link_libraries(slipstream_core PUBLIC slipstream_codec)
slipstream_target(slipstream_core)

# book, rolling VWAP, feed clock: pure logic, no I/O (header-only)
add_library(slipstream_engine INTERFACE)
target_link_libraries(slipstream_engine INTERFACE slipstream_core)

# blocking TCP over POSIX sockets
add_library(slipstream_net STATIC
  src/net/fd.cpp
  src/net/tcp.cpp
  src/net/wait.cpp
)
target_link_libraries(slipstream_net PUBLIC slipstream_codec)
slipstream_target(slipstream_net)

# CSV reading and wall-time-relative pacing
add_library(slipstream_replay STATIC
  src/replay/csv.cpp
)
target_link_libraries(slipstream_replay PUBLIC slipstream_core)
slipstream_target(slipstream_replay)

# MD and OE client logic; the executables below are thin wrappers
add_library(slipstream_clients STATIC
  src/clients/config.cpp
  src/clients/display.cpp
  src/clients/md_client.cpp
  src/clients/oe_client.cpp
)
target_link_libraries(slipstream_clients PUBLIC slipstream_net slipstream_replay)
slipstream_target(slipstream_clients)

# the server: epoll, so Linux only. Everything else also builds on macOS.
set(SLIPSTREAM_HAS_SERVER OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(SLIPSTREAM_HAS_SERVER ON)
  add_library(slipstream_server STATIC
    src/server/config.cpp
    src/server/event_log.cpp
    src/server/event_loop.cpp
    src/server/report.cpp
    src/server/server.cpp
  )
  target_link_libraries(slipstream_server PUBLIC slipstream_engine slipstream_net)
  slipstream_target(slipstream_server)

  add_executable(slipstream apps/slipstream.cpp)
  target_link_libraries(slipstream PRIVATE slipstream_server)
  slipstream_target(slipstream)
else()
  message(STATUS "slipstream server: Linux only (epoll); skipping on ")
endif()

# ---- executables ------------------------------------------------------------
add_executable(slipstream_md_client apps/md_client.cpp)
target_link_libraries(slipstream_md_client PRIVATE slipstream_clients)
slipstream_target(slipstream_md_client)

add_executable(slipstream_oe_client apps/oe_client.cpp)
target_link_libraries(slipstream_oe_client PRIVATE slipstream_clients)
slipstream_target(slipstream_oe_client)

# ---- tests ------------------------------------------------------------------
if(SLIPSTREAM_BUILD_TESTS)
  enable_testing()
  include(FetchContent)
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.15.2
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS NAMES GTest    # use an installed GTest first, download only if missing
  )
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK   OFF CACHE BOOL "" FORCE)  # we only need gtest
  FetchContent_MakeAvailable(googletest)

  find_package(Threads REQUIRED)  # loopback tests run a fake server on a second thread

  add_executable(slipstream_tests
    tests/codec/test_codec.cpp
    tests/codec/test_frame_parser.cpp
    tests/net/test_tcp.cpp
    tests/replay/test_csv.cpp
    tests/replay/test_pacer.cpp
    tests/clients/test_config.cpp
    tests/clients/test_clients.cpp
    tests/core/test_decimal.cpp
    tests/engine/test_rounding.cpp
    tests/engine/test_quote_vwap.cpp
    tests/engine/test_vwap_window.cpp
    tests/engine/test_book_and_clock.cpp
    tests/engine/test_stream_merge.cpp
    tests/net/test_out_buffer.cpp
  )
  if(SLIPSTREAM_HAS_SERVER)
    target_sources(slipstream_tests PRIVATE
      tests/server/test_server_config.cpp
      tests/server/test_server.cpp
    )
    target_link_libraries(slipstream_tests PRIVATE slipstream_server)
  endif()
  target_link_libraries(slipstream_tests PRIVATE
    slipstream_clients
    slipstream_engine
    slipstream_warnings
    Threads::Threads
    GTest::gtest_main
  )
  target_compile_definitions(slipstream_tests PRIVATE
    SLIPSTREAM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")

  include(GoogleTest)
  gtest_discover_tests(slipstream_tests)

  # the independent Python reference checker's own test (the $22.22 worked example)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME reference_checker_self_test
             COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_vwap.py --self-test)
  endif()
endif()

# ---- fuzzing ----------------------------------------------------------------
# Each fuzz target is one file defining LLVMFuzzerTestOneInput.
# Run: ./build/fuzz/fuzz_frame_parser -max_total_time=60
if(SLIPSTREAM_BUILD_FUZZ)
  set(_fuzz -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
  add_executable(fuzz_frame_parser fuzz/fuzz_frame_parser.cpp)
  target_link_libraries(fuzz_frame_parser PRIVATE slipstream_codec slipstream_warnings)
  target_compile_options(fuzz_frame_parser PRIVATE ${_fuzz})
  target_link_options(fuzz_frame_parser PRIVATE ${_fuzz})
  # Distro libFuzzer runtimes (Ubuntu) are built against libstdc++. Its symbols
  # live in std::__cxx11, ours in libc++'s std::__1, so linking both is safe.
  # --no-as-needed: the driver puts the fuzzer runtime after our libraries, so
  # a plain -lstdc++ looks unused at that point and gets dropped.
  if(SLIPSTREAM_LIBCXX AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(fuzz_frame_parser PRIVATE
      "LINKER:--push-state,--no-as-needed,-lstdc++,--pop-state")
  endif()
endif()
