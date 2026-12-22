add_executable(CrossPointProgressTest CrossPointProgressTest.cpp)
target_include_directories(CrossPointProgressTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/test/book_reading_stats_atomic/stubs
  ${REPO_ROOT}/src/activities/reader
  ${REPO_ROOT}/lib/Serialization
)
target_link_libraries(CrossPointProgressTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(CrossPointProgressTest)
