# shells/qt/CMakeLists.txt — native Qt GUI shell (the primary shell, ADR-3).
# Built only when WTNG_BUILD_QT=ON and a Qt6 toolchain is found. The Qt shell links
# wtng_core directly (it is C++), so no C ABI is needed in-process.

find_package(Qt6 REQUIRED COMPONENTS Widgets)

set(CMAKE_AUTOMOC ON)

add_library(wtng_qt_ui STATIC main_window.cpp epoch_tree_model.cpp treemap_widget.cpp spent_view.cpp files_view.cpp insights_view.cpp volumes.cpp
  scan_panel.cpp start_page.cpp access_dialog.cpp about_panel.cpp simple_view.cpp)
target_include_directories(wtng_qt_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wtng_qt_ui PUBLIC wtng_core Qt6::Widgets PRIVATE wtng_warnings)

# Under ThreadSanitizer on Linux each program of the shell tells the sanitizer how Qt ends its threads (tsan_join.cpp).
set(wtng_qt_sanitizer_sources "")
if(WTNG_SANITIZE STREQUAL "thread" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(wtng_qt_sanitizer_sources tsan_join.cpp)
endif()

add_executable(wtng_qt main.cpp ${wtng_qt_sanitizer_sources})
set_target_properties(wtng_qt PROPERTIES
  OUTPUT_NAME diskwiz-qt
  WIN32_EXECUTABLE ON
  MACOSX_BUNDLE ON
  # macOS keeps what the user allowed by this name.
  MACOSX_BUNDLE_GUI_IDENTIFIER io.github.alfishe.diskwiz.qt
  MACOSX_BUNDLE_BUNDLE_NAME "DiskWiz Qt")
target_link_libraries(wtng_qt PRIVATE wtng_qt_ui wtng_warnings)

if(WTNG_BUILD_BENCH)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(wtng_qt_bench bench_qt.cpp ${wtng_qt_sanitizer_sources})
  target_link_libraries(wtng_qt_bench PRIVATE wtng_qt_ui wtng_warnings wtng_test_tmp Qt6::Test)
endif()

if(WTNG_BUILD_TESTS)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(wtng_qt_tests test_qt.cpp ${wtng_qt_sanitizer_sources})
  target_link_libraries(wtng_qt_tests PRIVATE wtng_qt_ui wtng_warnings wtng_test_tmp Qt6::Test)
  add_test(NAME qt_shell COMMAND wtng_qt_tests)
  # No display needed; the engine's cache and history go into the build tree, not the user's profile.
  set_tests_properties(qt_shell PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;HOME=${CMAKE_CURRENT_BINARY_DIR}/home;LOCALAPPDATA=${CMAKE_CURRENT_BINARY_DIR}/home;WTNG_STATE_DIR=${CMAKE_CURRENT_BINARY_DIR}/home/state;TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp:report_thread_leaks=0")
  add_test(NAME qt_shell_daily_run COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:wtng_qt>
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/daily -P ${CMAKE_CURRENT_SOURCE_DIR}/test_daily_run.cmake)
endif()
