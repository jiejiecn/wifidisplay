# SPDX-License-Identifier: GPL-3.0-only
# Host core on macOS (ADR-008): virtual screens, ScreenCaptureKit capture, VideoToolbox H.264, plus the
# platform-neutral sources shared with host-windows/core. See docs/02-architecture.md section 3.4.
set(_win_core ${PROJECT_SOURCE_DIR}/host-windows/core)

add_library(ed_host_core STATIC
  src/clock_mac.cpp
  src/gpu_mac.mm
  src/h264_stream.cpp
  src/restore_guard.cpp
  src/screen_capture_source.mm
  src/videotoolbox_encoder.mm
  src/virtual_display_mac.mm
  ${_win_core}/src/annexb.cpp
  ${_win_core}/src/placement.cpp
  ${_win_core}/src/screen_manager.cpp
  ${_win_core}/src/session.cpp)
add_library(ed::host_core ALIAS ed_host_core)
target_include_directories(ed_host_core
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${_win_core}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${_win_core}/src)
# placement.h/.cpp need only RECT and POINT from <windows.h>.
set_source_files_properties(${_win_core}/src/placement.cpp src/virtual_display_mac.mm
  PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/compat)
target_link_libraries(ed_host_core PUBLIC ed::common ed::net
  "-framework AppKit" "-framework CoreFoundation" "-framework CoreGraphics" "-framework CoreMedia"
  "-framework CoreVideo" "-framework Foundation" "-framework IOKit" "-framework Metal"
  "-framework ScreenCaptureKit" "-framework VideoToolbox")
ed_apply_defaults(ed_host_core)

# Developer tool: lists displays and GPUs and records a display to an Annex-B file.
add_executable(wifidisplay-host-probe probe/main.mm)
ed_apply_defaults(wifidisplay-host-probe)
target_include_directories(wifidisplay-host-probe PRIVATE src)
target_link_libraries(wifidisplay-host-probe PRIVATE ed::host_core "-framework QuartzCore")
set_target_properties(wifidisplay-host-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
