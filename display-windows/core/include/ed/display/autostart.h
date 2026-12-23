// SPDX-License-Identifier: GPL-3.0-only
// 开机自动启动: one value in the current user's Run key (docs/02-architecture.md §3.3).
#pragma once

#include <string>

namespace ed::display {

inline constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr const wchar_t* kAutostartValue = L"ExtendedDisplayDisplay";

// The quoted executable path followed by --autostart.
std::wstring autostartCommand(const std::wstring& executable);

// Whether the value exists under HKEY_CURRENT_USER\<key>. Another key is for tests.
bool autostartEnabled(const std::wstring& key = kRunKey);
// Writes or removes the value. False when the registry cannot be changed.
bool setAutostart(bool on, const std::wstring& executable, const std::wstring& key = kRunKey);

}  // namespace ed::display
