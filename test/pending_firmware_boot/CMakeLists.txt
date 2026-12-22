add_executable(PendingFirmwareBootTest PendingFirmwareBootTest.cpp ${REPO_ROOT}/src/platform/PendingFirmwareBoot.cpp)
target_include_directories(PendingFirmwareBootTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stubs ${REPO_ROOT}/src/platform)
target_link_libraries(PendingFirmwareBootTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(PendingFirmwareBootTest)
