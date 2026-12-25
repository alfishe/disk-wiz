cmake_minimum_required(VERSION 3.24)
project(diskwiz LANGUAGES CXX C VERSION 0.1.0)

# ---------------------------------------------------------------------------------------
# DiskWiz — cross-platform disk space analyzer.
# This top-level build produces:
#   wtng_core   static library  (the engine; per-OS scanner sources are compiled in)
#   wtng_capi   shared library   (the stable C ABI the GUI shells link against)
#   wtng_server static library  (HTTP + WebSocket API behind `wtng-cli serve`)
#   wtng_cli    executable       (command-line scanner)
#   wtng_mcp_bridge executable   (MCP over stdio for agents, forwards to the server)
#   tests       gtest unit tests       (WTNG_BUILD_TESTS)
#   benchmarks  google-benchmark suite (WTNG_BUILD_BENCH)
# The Qt and Tauri GUI shells live under shells/ and are built separately (see their READMEs)
# or via WTNG_BUILD_QT once a Qt toolchain is available.
# ---------------------------------------------------------------------------------------

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)   # core is static but linked into a shared capi

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ---- options --------------------------------------------------------------------------
option(WTNG_BUILD_TESTS "Build gtest unit tests"           ON)
option(WTNG_BUILD_BENCH "Build google-benchmark benchmarks" ON)
option(WTNG_BUILD_FUZZ  "Build the fuzz targets (short runs join ctest)" ON)
option(WTNG_LIBFUZZER   "Drive fuzz targets with libFuzzer (clang or MSVC)" OFF)
option(WTNG_BUILD_CLI   "Build the command-line client"     ON)
option(WTNG_BUILD_SERVER "Build the agent server (wtng-cli serve)" ON)
option(WTNG_BUILD_CAPI  "Build the C-ABI shared library"    ON)
option(WTNG_BUILD_QT    "Build the Qt GUI shell (needs Qt6)" OFF)
option(WTNG_WITH_PERSIST "Build snapshot persistence (needs Arrow/SQLite)" OFF)
option(WTNG_SANITIZE    "Enable a sanitizer (address|undefined|thread)" "")

# A source tree without the tests (the public one) builds the programs only.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/core/tests/CMakeLists.txt")
  set(WTNG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(WTNG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
  set(WTNG_BUILD_FUZZ  OFF CACHE BOOL "" FORCE)
endif()

# std::stop_token and std::jthread are behind a switch in the libc++ of Xcode 16 and of LLVM before 20.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_FLAGS "-std=c++20")
  check_cxx_source_compiles("#include <stop_token>\n#include <thread>\nint main() { std::stop_source s; std::jthread t([](std::stop_token) {}); return s.stop_requested(); }"
                            WTNG_HAS_STOP_TOKEN)
  unset(CMAKE_REQUIRED_FLAGS)
  if(NOT WTNG_HAS_STOP_TOKEN)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fexperimental-library>)
    add_link_options(-fexperimental-library)
  endif()
endif()

include(Warnings)
include(Sanitizers)
include(TestTmp)

enable_testing()

if(WTNG_BUILD_SERVER)
  add_subdirectory(3rdparty)
else()
  add_subdirectory(3rdparty EXCLUDE_FROM_ALL)   # the engine takes the JSON headers from it
endif()
add_subdirectory(core)
if(WTNG_BUILD_CAPI)
  add_subdirectory(capi)
endif()
if(WTNG_BUILD_SERVER)
  add_subdirectory(server)
endif()
if(WTNG_BUILD_CLI)
  add_subdirectory(cli)
endif()
if(WTNG_BUILD_SERVER)
  add_subdirectory(bridge)
endif()
if(WTNG_BUILD_QT)
  add_subdirectory(shells/qt)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/poc/CMakeLists.txt")
  add_subdirectory(poc)
endif()


message(STATUS "DiskWiz configured: tests=${WTNG_BUILD_TESTS} bench=${WTNG_BUILD_BENCH} "
               "capi=${WTNG_BUILD_CAPI} cli=${WTNG_BUILD_CLI} server=${WTNG_BUILD_SERVER} qt=${WTNG_BUILD_QT} "
               "persist=${WTNG_WITH_PERSIST} sanitize=${WTNG_SANITIZE}")
