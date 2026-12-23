add_executable(ChapterCssTest ChapterCssTest.cpp
  ${REPO_ROOT}/lib/Epub/Epub/ChapterCss.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssParser.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp)
target_include_directories(ChapterCssTest BEFORE PRIVATE
  ${REPO_ROOT}/test/pxc_v2/stubs
  ${REPO_ROOT}/test/freertos_stubs
  ${REPO_ROOT}/test/fs_helpers/stubs
  ${REPO_ROOT}/lib/Epub
  ${REPO_ROOT}/lib/Epub/Epub
  ${REPO_ROOT}/lib/Epub/Epub/css
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/GfxRenderer
  ${REPO_ROOT}/lib/InflateReader
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/lib/uzlib/src
  ${REPO_ROOT}/lib/Utf8
  ${REPO_ROOT}/lib/ZipFile)
target_link_libraries(ChapterCssTest PRIVATE gtest_main crosspoint_test_common expat)
gtest_discover_tests(ChapterCssTest)
