# SPDX-License-Identifier: GPL-3.0-only
# Host application (Windows 10/11); see docs/adr/0006-ui-win32-direct2d.md.
enable_language(RC)

add_subdirectory(topology)
add_subdirectory(screen-service)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt)
  add_subdirectory(core)
endif()

add_subdirectory(driver-setup)

add_executable(ed-host WIN32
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
ed_apply_defaults(ed-host)
target_include_directories(ed-host PRIVATE src)
target_link_libraries(ed-host PRIVATE ed::ui ed::common ed::host_core ed::net ed::driver_setup_core ole32 shell32
  advapi32 imm32 user32)
# The installer, the service it installs and the driver package go beside ed-host.exe: 安装 runs them from there.
add_custom_target(ed-host-driver-setup ALL
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:ed-driver-setup> $<TARGET_FILE_DIR:ed-host>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:ed-screen-service> $<TARGET_FILE_DIR:ed-host>
  COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:ed-driver-setup>/driver $<TARGET_FILE_DIR:ed-host>/driver
  VERBATIM)
add_dependencies(ed-host-driver-setup ed-host ed-driver-setup ed-screen-service)
# The manifest (PerMonitorV2 DPI, Common Controls 6, UTF-8) is embedded from res/host.rc.
target_link_options(ed-host PRIVATE /MANIFEST:NO)
