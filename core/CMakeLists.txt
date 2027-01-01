# core/CMakeLists.txt — wtng_core static library. Platform scanner sources are compiled in
# per OS flavor, so the static lib for each platform embeds exactly its own fast path.

set(WTNG_CORE_SOURCES
  src/types.cpp
  src/model/arrivals.cpp
  src/model/file_store.cpp
  src/model/sharing.cpp          # bytes that several files have in common are counted once
  src/model/cache.cpp
  src/platform/to_trash.cpp      # moving to the trash; macOS: mac/to_trash.mm
  src/platform/disk_space.cpp    # the disk of a snapshot: its size, swap, what no scan sees
  src/platform/volumes.cpp       # the drives worth a scan, the same for every shell
  src/scan/generic_walk.cpp
  src/scan/fs_entry.cpp
  src/scan/reconcile.cpp
  src/scan/scanner_factory.cpp
  src/scan/session.cpp
  src/query/period.cpp
  src/query/insights.cpp
  src/query/about.cpp
  src/model/closed.cpp           # the folders that could not be listed, and why
  src/model/coverage.cpp          # how much of a disk the rules name
  src/query/search.cpp
  src/query/sort.cpp
  src/scan/scan_capability.cpp   # fast-vs-fallback decision + non-Windows probes
  src/view/treemap.cpp           # squarified treemap layout (TDD 13)
  src/viewmodel/viewmodel.cpp    # ViewModel: expand/collapse, sort, zoom, search, insights
  src/model/classify.cpp         # what kind of data, which application (TDD 07)
  src/model/history.cpp          # the sizes of earlier days, and what changed since
  src/model/daily.cpp            # a state for the history every day, through the system's scheduler
  src/model/recent.cpp
  src/model/cleanup.cpp          # what could go: caches, old temporary files, piles of copies
  src/model/spent.cpp           # what appeared or changed since a moment
  src/ntfs/usn.cpp               # reading the USN change journal through a read callback
  src/ntfs/mft_volume.cpp        # finding and reading the $MFT through a read callback
  src/ntfs/mft_parser.cpp        # pure NTFS parsing; compiled everywhere so its tests run on any OS
  src/ntfs/mft_reader_pipeline.cpp  # in-memory parse pipeline shared between scanner and tests
)

# Per-OS flavor: embed exactly one platform backend.
if(WIN32)
  list(APPEND WTNG_CORE_SOURCES src/platform/win/mft_scanner.cpp
                                src/platform/win/walk_scanner.cpp
                                src/platform/win/usn_tracker.cpp
                                src/platform/win/win_capability.cpp)
elseif(APPLE)
  enable_language(OBJCXX)
  list(APPEND WTNG_CORE_SOURCES src/platform/mac/bulk_scanner.cpp src/platform/mac/open_files.cpp
                                src/platform/mac/to_trash.mm)
  find_library(CORE_SERVICES CoreServices)
  find_library(FOUNDATION Foundation)
elseif(UNIX)
  list(APPEND WTNG_CORE_SOURCES src/platform/linux/walk_scanner.cpp
                                src/platform/linux/inotify_tracker.cpp)
endif()

# Files that one program replaces while others read them. A library of its own, as the bridge needs it but not the engine.
add_library(wtng_shared_io STATIC src/platform/shared_io.cpp)
target_include_directories(wtng_shared_io
  PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(wtng_shared_io PRIVATE wtng_warnings)

add_library(wtng_core STATIC ${WTNG_CORE_SOURCES})
add_library(wtng::core ALIAS wtng_core)

target_include_directories(wtng_core
  PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(wtng_core PRIVATE wtng_json wtng_shared_io wtng_warnings)

if(APPLE)
  target_link_libraries(wtng_core PUBLIC ${CORE_SERVICES} ${FOUNDATION})
endif()

if(WIN32)
  target_link_libraries(wtng_core PUBLIC ole32 shell32 uuid)
endif()

# Threads for the (future) reducer/worker pool and the parallel walkers.
find_package(Threads REQUIRED)
target_link_libraries(wtng_core PUBLIC Threads::Threads)

if(WTNG_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(WTNG_BUILD_FUZZ)
  add_subdirectory(fuzz)
endif()
if(WTNG_BUILD_BENCH)
  add_subdirectory(bench)
endif()

if(WTNG_BUILD_BENCH)
  add_executable(engine_bench bench/engine_bench.cpp)
  target_link_libraries(engine_bench PRIVATE wtng_core wtng_warnings wtng_test_tmp)
endif()

if(WTNG_BUILD_BENCH OR WTNG_BUILD_TESTS)
  add_executable(wtng_dump bench/dump.cpp)      # for tools/compare_scan.py
  target_link_libraries(wtng_dump PRIVATE wtng_core wtng_warnings)
endif()

# Each scanner of this system over a prepared tree, file by file against what the system says of every file, by a
# count that shares no code with the engine (doc/gaps.md, D6).
if(WTNG_BUILD_TESTS)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    set(scanners generic-walk)
    if(APPLE)
      list(APPEND scanners mac-walk mac-getattr mac-fts)
    elseif(WIN32)
      list(APPEND scanners win-walk)
    else()
      list(APPEND scanners linux-walk)
    endif()
    foreach(scanner ${scanners})
      add_test(NAME scan_matches_the_system_${scanner}
               COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/compare_scan.py $<TARGET_FILE:wtng_dump>
                       ${CMAKE_CURRENT_BINARY_DIR}/scan_check/${scanner} ${scanner} --make)
    endforeach()
    # The calls of the system that a scan takes for each entry, against a limit: what holds the speed of a scanner on
    # a machine that does other work (doc/gaps.md, R2). A sanitizer makes calls of its own, so not under one.
    if(NOT WTNG_SANITIZE)
      add_test(NAME scan_cost
               COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/scan_cost.py $<TARGET_FILE:wtng_dump>
                       ${CMAKE_CURRENT_BINARY_DIR}/scan_cost ${scanners})
      set_tests_properties(scan_cost PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    if(WIN32)   # the reader of the file table takes a whole volume: the one of tools/ntfs_test.ps1, as an administrator
      add_test(NAME scan_matches_the_system_ntfs-mft
               COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/compare_scan.py $<TARGET_FILE:wtng_dump>
                       env:WTNG_TEST_NTFS_VOLUME ntfs-mft --only wtng_scan_check --make)
      # The same volume by its folders: the top of a drive, whose path ends with a separator.
      add_test(NAME scan_matches_the_system_drive
               COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/compare_scan.py $<TARGET_FILE:wtng_dump>
                       env:WTNG_TEST_NTFS_VOLUME win-walk --only wtng_drive_check --make)
      # The tests of that volume share it (core/tests): one at a time.
      set_tests_properties(scan_matches_the_system_ntfs-mft scan_matches_the_system_drive PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK ntfs_volume)
      if(NOT WTNG_SANITIZE)
        add_test(NAME scan_cost_ntfs-mft
                 COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/scan_cost.py $<TARGET_FILE:wtng_dump>
                         env:WTNG_TEST_NTFS_VOLUME ntfs-mft --only wtng_scan_cost)
        set_tests_properties(scan_cost_ntfs-mft PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK ntfs_volume)
      endif()
    endif()
  else()
    message(STATUS "No Python 3: the scans are not compared with the system (tools/compare_scan.py)")
  endif()
endif()
