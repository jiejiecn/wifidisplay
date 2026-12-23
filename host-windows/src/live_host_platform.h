// SPDX-License-Identifier: GPL-3.0-only
// What the shared part of LiveHostViewModel asks the operating system: live_host_view_model_win.cpp, and
// host-macos/app/live_host_platform_mac.mm on macOS (which also hold the members that differ as a whole).
#pragma once
#include <cstdint>
#include <ctime>
#include <string>

namespace ed::host {

std::string utf8(const std::wstring& text);
std::wstring wide(const std::string& text);
std::string computerName();
std::uint64_t tickMs();  // monotonic
void localTime(std::time_t time, std::tm& out);

}  // namespace ed::host
