# SPDX-License-Identifier: GPL-3.0-only
# Host application (Windows 10/11); see docs/adr/0006-ui-win32-direct2d.md.
enable_language(RC)

add_subdirectory(topology)
add_subdirectory(screen-service)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt)
  add_subdirectory(core)
endif()

add_subdirectory(driver-setup)

add_executable(wifidisplay-host WIN32
  src/main.cpp
  src/autostart.cpp
  src/live_host_view_model.cpp
  src/live_host_view_model_win.cpp
  src/mock_host_view_model.cpp
  src/pair_dialog.cpp
  src/host_window.cpp
  src/host_dialog.cpp
  src/screen_dialog.cpp
  src/settings_dialog.cpp
  src/tray_menu.cpp
  src/screens_page.cpp
  src/simple_pages.cpp
  src/radar.cpp
  res/host.rc)
# The resource compiler's dependency scan does not see the files an .rc names.
set_source_files_properties(res/host.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/res/host.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/host.manifest;${CMAKE_CURRENT_SOURCE_DIR}/res/radar.png;${CMAKE_CURRENT_SOURCE_DIR}/res/radar-sweep.png;${CMAKE_CURRENT_SOURCE_DIR}/res/radar-top.png;${PROJECT_SOURCE_DIR}/ui-win32/res/orbit.png")
ed_apply_defaults(wifidisplay-host)
target_include_directories(wifidisplay-host PRIVATE src)
target_link_libraries(wifidisplay-host PRIVATE ed::ui ed::common ed::host_core ed::net ed::driver_setup_core ole32 shell32
  advapi32 imm32 user32)
# The installer, the service it installs and the driver package go beside wifidisplay-host.exe: 安装 runs them from there.
add_custom_target(wifidisplay-host-driver-setup ALL
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:wifidisplay-driver-setup> $<TARGET_FILE_DIR:wifidisplay-host>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:wifidisplay-screen-service> $<TARGET_FILE_DIR:wifidisplay-host>
  COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:wifidisplay-driver-setup>/driver $<TARGET_FILE_DIR:wifidisplay-host>/driver
  VERBATIM)
add_dependencies(wifidisplay-host-driver-setup wifidisplay-host wifidisplay-driver-setup wifidisplay-screen-service)
# The manifest (PerMonitorV2 DPI, Common Controls 6, UTF-8) is embedded from res/host.rc.
target_link_options(wifidisplay-host PRIVATE /MANIFEST:NO)
