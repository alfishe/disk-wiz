# capi/CMakeLists.txt — the stable C ABI as a shared library (TDD 00 §7).
add_library(wtng_capi SHARED src/wtng_capi.cpp)
add_library(wtng::capi ALIAS wtng_capi)

target_include_directories(wtng_capi
  PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(wtng_capi PRIVATE wtng_core wtng_json wtng_warnings)
target_compile_definitions(wtng_capi PRIVATE WTNG_CAPI_BUILD WTNG_VERSION="${PROJECT_VERSION}")

set_target_properties(wtng_capi PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  OUTPUT_NAME wtng)

# A tiny C-only consumer that links the ABI, to prove no C++ leaks across the boundary.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/abi_smoke.c")
  add_executable(wtng_capi_abi_test test/abi_smoke.c)
  target_link_libraries(wtng_capi_abi_test PRIVATE wtng_capi)
  add_test(NAME capi_abi_smoke COMMAND wtng_capi_abi_test)
  # Scans write a cache under the profile directory: keep the user's one out of it.
  set_tests_properties(capi_abi_smoke PROPERTIES ENVIRONMENT
    "HOME=${CMAKE_CURRENT_BINARY_DIR}/home;LOCALAPPDATA=${CMAKE_CURRENT_BINARY_DIR}/home")
endif()

if(WTNG_BUILD_TESTS)
  add_executable(wtng_capi_tests test/test_capi.cpp ${CMAKE_SOURCE_DIR}/core/tests/test_env.cpp)
  # The engine's path helpers are compiled in: the shared library does not export them.
  target_link_libraries(wtng_capi_tests PRIVATE wtng_capi wtng_core wtng_json wtng_warnings wtng_test_tmp GTest::gtest_main)
  target_include_directories(wtng_capi_tests PRIVATE ${CMAKE_SOURCE_DIR}/core/tests)
  include(GoogleTest)
  gtest_discover_tests(wtng_capi_tests DISCOVERY_TIMEOUT 60)
  if(NOT WIN32)
    add_executable(wtng_capi_oom_tests test/test_capi_oom.cpp ${CMAKE_SOURCE_DIR}/core/tests/test_env.cpp)
    target_link_libraries(wtng_capi_oom_tests PRIVATE wtng_capi wtng_core wtng_warnings wtng_test_tmp GTest::gtest_main)
    target_include_directories(wtng_capi_oom_tests PRIVATE ${CMAKE_SOURCE_DIR}/core/tests)
    gtest_discover_tests(wtng_capi_oom_tests DISCOVERY_TIMEOUT 60)
  endif()
endif()
