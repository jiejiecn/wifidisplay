# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.21)

project(ExtendedDisplay
  VERSION 0.2.9
  DESCRIPTION "Wireless extended display: Host (Win10/11) + Display (Win7~11 / Android 11+)"
  VERSION 0.2.6
  DESCRIPTION "Wireless extended display: Host (Win10/11, macOS 13+) + Display (Win7~11 / Android 11+)"
  LANGUAGES CXX)
enable_language(C)  # third_party/monocypher

if(NOT WIN32 AND NOT APPLE)
  message(FATAL_ERROR "The C++ tree targets Windows x64 and macOS (Android lives in display-android/ with Gradle).")
endif()

if(APPLE)
  enable_language(OBJCXX)  # AppKit, ScreenCaptureKit, VideoToolbox
  # swiftc does not follow CMAKE_OSX_DEPLOYMENT_TARGET by itself.
  if(CMAKE_OSX_ARCHITECTURES)
    set(_arch ${CMAKE_OSX_ARCHITECTURES})
  else()
    set(_arch ${CMAKE_SYSTEM_PROCESSOR})
  endif()
  if(CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_Swift_COMPILER_TARGET ${_arch}-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET})
  endif()
  enable_language(Swift)   # CryptoKit (net-macos)
  # clang++ links the programs that contain the little Swift there is, not swiftc.
  set(CMAKE_Swift_LINKER_PREFERENCE_PROPAGATES OFF)
  set(CMAKE_OBJCXX_STANDARD 20)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
  set(CMAKE_OBJCXX_EXTENSIONS OFF)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(EdCompilerOptions)

option(ED_BUILD_TESTS   "Build unit tests (requires GoogleTest via vcpkg)" ON)
option(ED_BUILD_HOST    "Build host-windows"    ON)
option(ED_BUILD_DISPLAY "Build display-windows" ON)
if(APPLE)
  set(ED_BUILD_DISPLAY OFF)  # there is no macOS Display
endif()

# Platform-neutral core: protocol, framing, stats. No Windows headers allowed here.
add_subdirectory(common)

# Shared Win32 + Direct2D UI toolkit (Win7 SP1 compatible; see docs/adr/0006-ui-win32-direct2d.md)
if(APPLE)
  # The same ed::net, built from net-win32's portable sources (docs/02-architecture.md section 3.4).
  add_subdirectory(net-macos)
elseif(ED_BUILD_HOST OR ED_BUILD_DISPLAY)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/net-win32/CMakeLists.txt)
    add_subdirectory(net-win32)
  endif()
  add_subdirectory(ui-win32)
endif()

if(ED_BUILD_HOST)
  if(APPLE)
    add_subdirectory(host-macos)
  else()
    add_subdirectory(host-windows)
  endif()
endif()

if(ED_BUILD_DISPLAY)
  add_subdirectory(display-windows)
endif()

if(ED_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
