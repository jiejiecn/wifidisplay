# SPDX-License-Identifier: GPL-3.0-only
# "wifidisplay.app" (ADR-008). The bundle is put together here: MACOSX_BUNDLE would name it after the executable.
set(_shared ${PROJECT_SOURCE_DIR}/host-windows/src)
set(_bundle "${CMAKE_CURRENT_BINARY_DIR}/wifidisplay.app")

# The window and the mock view model: the application and tests/host-macos/ui_test.mm.
add_library(ed_host_ui OBJECT
  ui_common.mm
  art.mm
  controls.mm
  screens_page.mm
  connect_page.mm
  settings_page.mm
  simple_pages.mm
  pair_dialog.mm
  app_settings_dialog.mm
  host_window.mm
  mock_scene.cpp
  ${_shared}/mock_host_view_model.cpp)
ed_apply_defaults(ed_host_ui)
target_include_directories(ed_host_ui PUBLIC . ${_shared})
target_link_libraries(ed_host_ui PUBLIC ed::common "-framework AppKit" "-framework CoreGraphics")

add_executable(wifidisplay-host
  main.mm
  status_item.mm
  live_host_platform_mac.mm
  ${_shared}/live_host_view_model.cpp)
ed_apply_defaults(wifidisplay-host)
# The shared sources leave trailing members of aggregates to their defaults.
set_source_files_properties(${_shared}/live_host_view_model.cpp ${_shared}/mock_host_view_model.cpp mock_scene.cpp
  PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
target_link_libraries(wifidisplay-host PRIVATE ed_host_ui ed::host_core ed::net ed::common
  "-framework AppKit" "-framework CoreGraphics" "-framework ServiceManagement" "-framework SystemConfiguration"
  "-framework UserNotifications")
set_target_properties(wifidisplay-host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_bundle}/Contents/MacOS")

configure_file(Info.plist.in "${_bundle}/Contents/Info.plist" @ONLY)

set(_icon_source ${PROJECT_SOURCE_DIR}/docs/mockups/v4/identity/cosmos/computer.png)
set(_icns ${CMAKE_CURRENT_BINARY_DIR}/AppIcon.icns)
add_custom_command(OUTPUT ${_icns}
  COMMAND ${CMAKE_COMMAND} -DSOURCE=${_icon_source} -DOUTPUT=${_icns} -P ${CMAKE_CURRENT_SOURCE_DIR}/make_icns.cmake
  DEPENDS ${_icon_source} make_icns.cmake
  VERBATIM)
add_custom_target(wifidisplay-host-icon DEPENDS ${_icns})
add_dependencies(wifidisplay-host wifidisplay-host-icon)

# Signature over the whole bundle: the permissions macOS remembers are tied to it. An ad-hoc one ("-") is known
# only by the hash of the code, so every new build has to be allowed again; a certificate's identity keeps the
# permissions (tools/create-signing-cert-macos.sh).
set(ED_CODESIGN_IDENTITY "-" CACHE STRING "codesign identity of wifidisplay.app; - is an ad-hoc signature")
add_custom_command(TARGET wifidisplay-host POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_bundle}/Contents/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_icns} "${_bundle}/Contents/Resources/AppIcon.icns"
  COMMAND codesign --force --sign "${ED_CODESIGN_IDENTITY}" --identifier org.extendeddisplay.host "${_bundle}"
  VERBATIM)
