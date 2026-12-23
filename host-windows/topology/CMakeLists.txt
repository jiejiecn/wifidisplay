# SPDX-License-Identifier: GPL-3.0-only
# Display arrangement (CCD API), shared by the driver installer and the virtual display backend.
add_library(ed_display_topology STATIC display_topology.cpp)
add_library(ed::display_topology ALIAS ed_display_topology)
ed_apply_defaults(ed_display_topology)
target_include_directories(ed_display_topology PUBLIC include)
target_link_libraries(ed_display_topology PUBLIC user32 cfgmgr32)
