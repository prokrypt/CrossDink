add_executable(BookReadingStatsAtomicTest
  BookReadingStatsAtomicTest.cpp
  ReadingStatsLinkStubs.cpp
  ${REPO_ROOT}/src/activities/reader/BookReadingStats.cpp
  ${REPO_ROOT}/src/activities/reader/StatsCounterId.cpp
  ${REPO_ROOT}/src/util/StatsStorage.cpp
  ${REPO_ROOT}/src/sync/SyncFiles.cpp
  ${REPO_ROOT}/lib/uzlib/src/uzlib_checksums.c
)

target_include_directories(BookReadingStatsAtomicTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/activities/reader
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/lib/uzlib/src
)

target_link_libraries(BookReadingStatsAtomicTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(BookReadingStatsAtomicTest)

add_executable(GlobalStatsSlotsTest
  GlobalStatsSlotsTest.cpp
  GlobalStatsLinkStubs.cpp
  ${REPO_ROOT}/src/activities/reader/GlobalReadingStats.cpp
  ${REPO_ROOT}/src/activities/reader/StatsCounterId.cpp
  ${REPO_ROOT}/src/util/StatsStorage.cpp
  ${REPO_ROOT}/src/sync/SyncFiles.cpp
  ${REPO_ROOT}/lib/uzlib/src/uzlib_checksums.c
)
target_include_directories(GlobalStatsSlotsTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/activities/reader
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/lib/uzlib/src
)
target_link_libraries(GlobalStatsSlotsTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(GlobalStatsSlotsTest)
