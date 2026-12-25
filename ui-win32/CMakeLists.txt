# SPDX-License-Identifier: GPL-3.0-only
# Shared Win32 + Direct2D 1.0 + DirectWrite 1.0 UI toolkit (Windows 7 SP1 compatible, see ADR-006).
add_library(ed_ui STATIC
  src/accessibility.cpp
  src/app_icon.cpp
  src/canvas.cpp
  src/cosmos.cpp
  src/icons.cpp
  src/tray_icon.cpp
  src/widget.cpp
  src/widgets.cpp
  src/window.cpp)
add_library(ed::ui ALIAS ed_ui)
target_include_directories(ed_ui PUBLIC include)
ed_apply_defaults(ed_ui WIN7)
target_link_libraries(ed_ui PUBLIC d2d1 dwrite windowscodecs dwmapi user32 gdi32 ole32 oleaut32 uuid shell32 uiautomationcore)
