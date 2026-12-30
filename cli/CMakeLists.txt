# cli/CMakeLists.txt — command-line scanner.
add_executable(wtng_cli main.cpp daily_command.cpp coverage_command.cpp report_command.cpp)
set_target_properties(wtng_cli PROPERTIES OUTPUT_NAME wtng-cli)
target_link_libraries(wtng_cli PRIVATE wtng_core wtng_json wtng_warnings)
if(WTNG_BUILD_SERVER)
  target_link_libraries(wtng_cli PRIVATE wtng_server)
  target_compile_definitions(wtng_cli PRIVATE WTNG_WITH_SERVER)
endif()

if(WTNG_BUILD_TESTS)
  # The parts that change nothing outside the state directory. Switching a job on is up to the unit tests,
  # with a scheduler of their own.
  add_test(NAME cli_scans_anew COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:wtng_cli> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/anew
           -P ${CMAKE_CURRENT_SOURCE_DIR}/test_scan.cmake)
  add_test(NAME cli_report COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:wtng_cli> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/report
           -P ${CMAKE_CURRENT_SOURCE_DIR}/test_report.cmake)
  add_test(NAME cli_daily COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:wtng_cli> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/daily
           -P ${CMAKE_CURRENT_SOURCE_DIR}/test_daily.cmake)
endif()
