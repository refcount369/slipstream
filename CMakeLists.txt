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

# ---- codec library ----------------------------------------------------------
# Sources are listed by hand, not globbed: CMake can't see new files from a
# glob until you re-run configure, and an explicit list shows up in diffs.
add_library(slipstream_codec STATIC
  src/codec/frame_parser.cpp
)
target_include_directories(slipstream_codec PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(slipstream_codec
  PUBLIC  slipstream_sanitizers      # must reach every executable that links us
  PRIVATE slipstream_warnings
)
if(SLIPSTREAM_CLANG_TIDY)
  set_target_properties(slipstream_codec PROPERTIES CXX_CLANG_TIDY "${CLANG_TIDY_EXE}")
endif()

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

  add_executable(slipstream_tests
    tests/codec/test_codec.cpp
    tests/codec/test_frame_parser.cpp
  )
  target_link_libraries(slipstream_tests PRIVATE
    slipstream_codec
    slipstream_warnings
    GTest::gtest_main
  )

  include(GoogleTest)
  gtest_discover_tests(slipstream_tests)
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
