# Dependencies.cmake — fetch test/bench dependencies. Used by core/tests and core/bench.
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# GoogleTest --------------------------------------------------------------------------
function(wtng_require_gtest)
  if(TARGET GTest::gtest_main)
    return()
  endif()
  # find_package(GTest QUIET)
  # if(GTest_FOUND)
  #   return()
  # endif()
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.15.2
    GIT_SHALLOW    TRUE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
endfunction()

# Google Benchmark --------------------------------------------------------------------
function(wtng_require_benchmark)
  if(TARGET benchmark::benchmark)
    return()
  endif()
  find_package(benchmark QUIET)
  if(benchmark_FOUND)
    return()
  endif()
  FetchContent_Declare(googlebenchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.9.0
    GIT_SHALLOW    TRUE)
  set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googlebenchmark)
endfunction()
