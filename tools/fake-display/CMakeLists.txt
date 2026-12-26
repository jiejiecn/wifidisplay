# SPDX-License-Identifier: GPL-3.0-only
# macOS developer tools for the end-to-end run of tools/e2e-macos.sh (docs/06-macos-host-tasks.md card D):
# a command line display and the helper that looks at, and draws on, the screens. Not shipped.
add_executable(wifidisplay-fake-display main.mm video_decoder.mm)
ed_apply_defaults(wifidisplay-fake-display)
target_link_libraries(wifidisplay-fake-display PRIVATE ed::common ed::net
  "-framework CoreFoundation" "-framework CoreGraphics" "-framework CoreMedia" "-framework CoreVideo"
  "-framework Foundation" "-framework ImageIO" "-framework VideoToolbox")

add_executable(wifidisplay-e2e-helper e2e_helper.mm)
ed_apply_defaults(wifidisplay-e2e-helper)
target_link_libraries(wifidisplay-e2e-helper PRIVATE ed::common ed::net
  "-framework AppKit" "-framework CoreGraphics" "-framework ImageIO" "-framework QuartzCore")

set_target_properties(wifidisplay-fake-display wifidisplay-e2e-helper PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
