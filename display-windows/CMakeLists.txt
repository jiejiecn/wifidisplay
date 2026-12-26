# SPDX-License-Identifier: GPL-3.0-only
# Display application (Windows 7 SP1 ~ 11 x64): UI (docs/adr/0006-ui-win32-direct2d.md) over ed_display_core.
enable_language(RC)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt)
  add_subdirectory(core)
endif()

add_executable(wifidisplay-display WIN32
  src/main.cpp
  src/mock_display_view_model.cpp
  src/live_display_view_model.cpp
  src/live_runtime.cpp
  src/display_window.cpp
  src/config_view.cpp
  src/settings_dialog.cpp
  src/runtime_view.cpp
  src/demo_frame_renderer.cpp
  src/confirm_dialog.cpp
  res/display.rc)
# The resource compiler's dependency scan does not see the files an .rc names.
set_source_files_properties(res/display.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/res/display.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/display.manifest;${PROJECT_SOURCE_DIR}/ui-win32/res/orbit.png")
ed_apply_defaults(wifidisplay-display WIN7)
target_include_directories(wifidisplay-display PRIVATE src)
target_link_libraries(wifidisplay-display PRIVATE ed::display_core ed::net ed::ui ed::common shell32 comctl32 advapi32)
# The manifest (PerMonitorV2/System DPI, Common Controls 6, supportedOS Win7..Win10) is embedded from res/display.rc.
target_link_options(wifidisplay-display PRIVATE /MANIFEST:NO)
