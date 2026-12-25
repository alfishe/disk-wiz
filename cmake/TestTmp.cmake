# TestTmp.cmake — link wtng_test_tmp into tests, fuzz targets and benchmarks: see core/tests/test_tmp.cpp.
add_library(wtng_test_tmp INTERFACE)
target_sources(wtng_test_tmp INTERFACE ${CMAKE_SOURCE_DIR}/core/tests/test_tmp.cpp)
target_compile_definitions(wtng_test_tmp INTERFACE "WTNG_SCRATCH=\"${CMAKE_SOURCE_DIR}/scratch/tmp\"")
