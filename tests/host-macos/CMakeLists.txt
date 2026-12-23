# SPDX-License-Identifier: GPL-3.0-only
# The macOS Host core. ed_mac_tests needs no permission and touches nothing on the desktop; ed_mac_live_tests
# adds virtual screens and captures them, only with ED_TEST_VDD=1 and screen recording allowed.
set(_core ${PROJECT_SOURCE_DIR}/host-macos/core)

add_executable(ed_mac_tests encoder_test.mm restore_guard_test.cpp stream_test.cpp system_test.cpp)
ed_apply_defaults(ed_mac_tests)
target_include_directories(ed_mac_tests PRIVATE ${_core}/src ${PROJECT_SOURCE_DIR}/host-windows/core/src)
set_source_files_properties(stream_test.cpp PROPERTIES INCLUDE_DIRECTORIES ${_core}/compat)
target_link_libraries(ed_mac_tests PRIVATE ed::host_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(ed_mac_tests)

add_executable(ed_mac_live_tests live_test.mm)
ed_apply_defaults(ed_mac_live_tests)
target_include_directories(ed_mac_live_tests PRIVATE ${PROJECT_SOURCE_DIR}/host-windows/core/src)
target_link_libraries(ed_mac_live_tests PRIVATE ed::host_core "-framework QuartzCore" GTest::gtest)
# One at a time: they share the desktop.
gtest_discover_tests(ed_mac_live_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)

# The window with the mock view model, never ordered front. Needs no permission.
add_executable(ed_mac_ui_tests ui_test.mm)
ed_apply_defaults(ed_mac_ui_tests)
target_link_libraries(ed_mac_ui_tests PRIVATE ed_host_ui GTest::gtest)
gtest_discover_tests(ed_mac_ui_tests PROPERTIES TIMEOUT 60)
