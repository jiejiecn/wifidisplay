// SPDX-License-Identifier: GPL-3.0-only
// 开机自动启动: a value under HKCU\...\Run that starts this program with --autostart
// (docs/02-architecture.md section 3.3).
#pragma once
#include <string>

namespace ed::host {

inline constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr const wchar_t* kRunValue = L"ExtendedDisplayHost";

// "<path of this program>" --autostart
std::wstring autostartCommand();

// The key is a parameter for the tests only.
bool autostartEnabled(const wchar_t* key = kRunKey);
bool setAutostartEnabled(bool on, const wchar_t* key = kRunKey);

}  // namespace ed::host
