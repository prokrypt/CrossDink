add_executable(BookMetadataBuildTest BookMetadataBuildTest.cpp
  ${REPO_ROOT}/lib/Epub/Epub/BookMetadataCache.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp)
target_include_directories(BookMetadataBuildTest BEFORE PRIVATE
  ${REPO_ROOT}/test/pxc_v2/stubs
  ${REPO_ROOT}/test/freertos_stubs
  ${REPO_ROOT}/lib/Epub/Epub
  stubs
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/lib/Utf8
  ${REPO_ROOT}/lib/ZipFile)
target_link_libraries(BookMetadataBuildTest PRIVATE gtest_main crosspoint_test_common)
gtest_discover_tests(BookMetadataBuildTest)
