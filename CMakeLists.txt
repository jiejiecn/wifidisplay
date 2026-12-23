# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.21)

project(ExtendedDisplay
  VERSION 0.2.6
  DESCRIPTION "Wireless extended display: Host (Win10/11) + Display (Win7~11 / Android 11+)"
  LANGUAGES CXX)
enable_language(C)  # third_party/monocypher

if(NOT WIN32)
  message(FATAL_ERROR "The C++ tree currently targets Windows x64 only (Android lives in display-android/ with Gradle).")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(EdCompilerOptions)

option(ED_BUILD_TESTS   "Build unit tests (requires GoogleTest via vcpkg)" ON)
option(ED_BUILD_HOST    "Build host-windows"    ON)
option(ED_BUILD_DISPLAY "Build display-windows" ON)

# Platform-neutral core: protocol, framing, stats. No Windows headers allowed here.
add_subdirectory(common)

# Shared Win32 + Direct2D UI toolkit (Win7 SP1 compatible; see docs/adr/0006-ui-win32-direct2d.md)
if(ED_BUILD_HOST OR ED_BUILD_DISPLAY)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/net-win32/CMakeLists.txt)
    add_subdirectory(net-win32)
  endif()
  add_subdirectory(ui-win32)
endif()

if(ED_BUILD_HOST)
  add_subdirectory(host-windows)
endif()

if(ED_BUILD_DISPLAY)
  add_subdirectory(display-windows)
endif()

if(ED_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
