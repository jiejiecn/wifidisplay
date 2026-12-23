# SPDX-License-Identifier: GPL-3.0-only
# Host application on macOS (ADR-008, docs/02-architecture.md section 3.4).
foreach(part core app)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${part}/CMakeLists.txt)
    add_subdirectory(${part})
  endif()
endforeach()
# Developer tools of the end-to-end run (tools/e2e-macos.sh).
if(EXISTS ${PROJECT_SOURCE_DIR}/tools/fake-display/CMakeLists.txt)
  add_subdirectory(${PROJECT_SOURCE_DIR}/tools/fake-display ${CMAKE_BINARY_DIR}/tools/fake-display)
endif()
