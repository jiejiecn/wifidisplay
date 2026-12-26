# SPDX-License-Identifier: GPL-3.0-only
find_package(GTest CONFIG REQUIRED)

add_executable(ed_common_tests
  common/media_packet_test.cpp
  common/fragmenter_reassembler_test.cpp
  common/control_framing_test.cpp
  common/control_messages_test.cpp
  common/clock_sync_test.cpp
  common/stats_test.cpp
  common/log_test.cpp
  common/codec_options_test.cpp
  common/cpace_test.cpp
  common/keys_test.cpp
  common/pairing_code_test.cpp
  common/handshake_test.cpp
  common/packet_crypto_test.cpp)
ed_apply_defaults(ed_common_tests WIN7)
target_link_libraries(ed_common_tests PRIVATE ed::common ed_monocypher GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(ed_common_tests)

# mDNS / DNS-SD: messages, TXT record, responder and browser logic (ed/discovery/).
add_executable(ed_discovery_tests common/discovery_test.cpp)
ed_apply_defaults(ed_discovery_tests WIN7)
target_link_libraries(ed_discovery_tests PRIVATE ed::common GTest::gtest GTest::gtest_main)
gtest_discover_tests(ed_discovery_tests)

# Responder and browser on this machine's network (ed/net/mdns.h).
if(TARGET ed_net)
  add_executable(ed_mdns_tests net/mdns_test.cpp)
  ed_apply_defaults(ed_mdns_tests WIN7)
  target_link_libraries(ed_mdns_tests PRIVATE ed::net GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_mdns_tests)
endif()

if(TARGET ed_net)
  add_executable(ed_net_tests
    net/endpoint_test.cpp
    net/udp_socket_test.cpp
    net/control_channel_test.cpp
    net/aes_gcm_test.cpp
    net/stores_test.cpp
    net/secure_channel_test.cpp)
  ed_apply_defaults(ed_net_tests WIN7)
  target_link_libraries(ed_net_tests PRIVATE ed::net GTest::gtest GTest::gtest_main)
  if(WIN32)
    target_link_libraries(ed_net_tests PRIVATE ws2_32)
  else()
    # Tests that use plain sockets include the Winsock subset of net-macos.
    target_include_directories(ed_net_tests PRIVATE ${PROJECT_SOURCE_DIR}/net-macos/src)
  endif()
  gtest_discover_tests(ed_net_tests)
endif()

# Settings files and JSONL logs (ed/util/json_file.h).
add_executable(ed_util_tests common/json_file_test.cpp)
ed_apply_defaults(ed_util_tests WIN7)
target_link_libraries(ed_util_tests PRIVATE ed::common GTest::gtest GTest::gtest_main)
gtest_discover_tests(ed_util_tests)

# Shared UI toolkit: parts that need no window.
if(TARGET ed_ui)
  add_executable(ed_ui_tests ui/app_icon_test.cpp ui/tray_menu_test.cpp ui/window_close_test.cpp ui/overlay_test.cpp ui/canvas_test.cpp
    ui/accessibility_test.cpp)
  ed_apply_defaults(ed_ui_tests WIN7)
  target_include_directories(ed_ui_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui-win32/src)
  target_link_libraries(ed_ui_tests PRIVATE ed::ui ole32 oleaut32 GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_ui_tests)
endif()

# HostSession against a fake display on 127.0.0.1 (host-windows/core).
if(WIN32 AND ED_BUILD_HOST AND TARGET ed_host_core)
  add_executable(ed_host_tests host/session_test.cpp host/settings_test.cpp host/screen_manager_test.cpp
    host/pair_dialog_test.cpp host/tray_menu_test.cpp host/screen_order_test.cpp
    ${CMAKE_SOURCE_DIR}/host-windows/src/tray_menu.cpp
    ${CMAKE_SOURCE_DIR}/host-windows/src/autostart.cpp
    ${CMAKE_SOURCE_DIR}/host-windows/src/mock_host_view_model.cpp
    ${CMAKE_SOURCE_DIR}/host-windows/src/pair_dialog.cpp)
  ed_apply_defaults(ed_host_tests)
  target_include_directories(ed_host_tests PRIVATE ${CMAKE_SOURCE_DIR}/host-windows/src)
  target_link_libraries(ed_host_tests PRIVATE ed::host_core ed::driver_setup_core ed::net ed::ui d3d11 dxgi winmm GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_host_tests)
endif()

# The Host's main view, pages and dialogs, on windows that are not shown.
if(WIN32 AND ED_BUILD_HOST AND TARGET ed_host_core AND TARGET ed_ui)
  set(ed_host_src ${PROJECT_SOURCE_DIR}/host-windows/src)
  add_executable(ed_host_ui_tests host/view_test.cpp
    ${ed_host_src}/mock_host_view_model.cpp
    ${ed_host_src}/host_window.cpp
    ${ed_host_src}/screens_page.cpp
    ${ed_host_src}/simple_pages.cpp
    ${ed_host_src}/radar.cpp
    ${ed_host_src}/host_dialog.cpp
    ${ed_host_src}/screen_dialog.cpp
    ${ed_host_src}/settings_dialog.cpp
    ${ed_host_src}/pair_dialog.cpp)
  target_include_directories(ed_host_ui_tests PRIVATE ${ed_host_src})
  ed_apply_defaults(ed_host_ui_tests)
  target_link_libraries(ed_host_ui_tests PRIVATE ed::host_core ed::driver_setup_core ed::ui ed::common imm32 shell32
    GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_host_ui_tests)
endif()

# macOS: the portable Host tests (the others drive the Win32 application) and the Mac core's own.
if(APPLE AND ED_BUILD_HOST AND TARGET ed_host_core)
  add_executable(ed_host_tests host/session_test.cpp host/screen_manager_test.cpp host/screen_order_test.cpp)
  ed_apply_defaults(ed_host_tests)
  target_include_directories(ed_host_tests PRIVATE ${PROJECT_SOURCE_DIR}/host-windows/src)
  target_link_libraries(ed_host_tests PRIVATE ed::host_core ed::net GTest::gtest GTest::gtest_main)
  # Session tests measure frame rates with a real encoder: ctest -j runs nothing beside them.
  gtest_discover_tests(ed_host_tests TEST_FILTER "-Session.*")
  gtest_discover_tests(ed_host_tests TEST_FILTER "Session.*" PROPERTIES RUN_SERIAL TRUE)
endif()
if(APPLE AND ED_BUILD_HOST AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/host-macos/CMakeLists.txt)
  add_subdirectory(host-macos)
endif()

# DisplaySession against a fake Host on 127.0.0.1 (software decoder, no window).
if(ED_BUILD_DISPLAY AND TARGET ed_display_core)
  add_executable(ed_display_tests display/session_test.cpp
    ${PROJECT_SOURCE_DIR}/display-windows/src/live_display_view_model.cpp)
  target_include_directories(ed_display_tests PRIVATE ${PROJECT_SOURCE_DIR}/display-windows/src)
  ed_apply_defaults(ed_display_tests WIN7)
  target_compile_definitions(ed_display_tests PRIVATE
    ED_DISPLAY_TEST_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/display/assets")
  target_link_libraries(ed_display_tests PRIVATE ed::display_core ws2_32 advapi32 GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_display_tests)
endif()

# The display's main view and 设置 dialog, on windows that are not shown on screen.
if(ED_BUILD_DISPLAY AND TARGET ed_display_core AND TARGET ed_ui)
  set(ed_display_src ${PROJECT_SOURCE_DIR}/display-windows/src)
  add_executable(ed_display_ui_tests display/view_test.cpp
    ${ed_display_src}/live_display_view_model.cpp
    ${ed_display_src}/mock_display_view_model.cpp
    ${ed_display_src}/display_window.cpp
    ${ed_display_src}/config_view.cpp
    ${ed_display_src}/settings_dialog.cpp
    ${ed_display_src}/runtime_view.cpp
    ${ed_display_src}/demo_frame_renderer.cpp
    ${ed_display_src}/confirm_dialog.cpp)
  target_include_directories(ed_display_ui_tests PRIVATE ${ed_display_src})
  ed_apply_defaults(ed_display_ui_tests WIN7)
  target_link_libraries(ed_display_ui_tests PRIVATE ed::display_core ed::ui ed::common comctl32 advapi32 shell32
    GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_display_ui_tests)
endif()

# Pure parts of the driver installer (host-windows/driver-setup); changes nothing on the system.
if(ED_BUILD_HOST AND TARGET ed_driver_setup_core)
  find_package(nlohmann_json CONFIG REQUIRED)
  add_executable(ed_driver_setup_tests host/driver_setup_test.cpp)
  ed_apply_defaults(ed_driver_setup_tests)
  target_compile_definitions(ed_driver_setup_tests PRIVATE
    ED_VDD_PACKAGE_DIR="${PROJECT_SOURCE_DIR}/third_party/vdd"
    ED_SCREEN_SERVICE_FILE="$<TARGET_FILE_NAME:wifidisplay-screen-service>")
  target_link_libraries(ed_driver_setup_tests PRIVATE ed::driver_setup_core nlohmann_json::nlohmann_json
    GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_driver_setup_tests)
endif()

# Virtual screen placement; with ED_TEST_VDD=1 also live tests against the installed driver.
if(WIN32 AND ED_BUILD_HOST AND TARGET ed_host_core)
  add_executable(ed_vdd_tests host/virtual_display_test.cpp)
  ed_apply_defaults(ed_vdd_tests)
  target_include_directories(ed_vdd_tests PRIVATE ${CMAKE_SOURCE_DIR}/host-windows/core/src)
  target_link_libraries(ed_vdd_tests PRIVATE ed::host_core ed::display_topology ed::screen_pipe d3d11 GTest::gtest)
  gtest_discover_tests(ed_vdd_tests)
endif()

# The screen service's protocol, pipe server and client (no elevation, a pipe of the test's own).
if(ED_BUILD_HOST AND TARGET ed_screen_pipe)
  add_executable(ed_screen_service_tests host/screen_service_test.cpp)
  ed_apply_defaults(ed_screen_service_tests)
  target_link_libraries(ed_screen_service_tests PRIVATE ed::screen_pipe GTest::gtest GTest::gtest_main)
  gtest_discover_tests(ed_screen_service_tests)
endif()
