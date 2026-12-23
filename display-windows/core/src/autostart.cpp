// SPDX-License-Identifier: GPL-3.0-only
#include "ed/display/autostart.h"

#include <windows.h>

namespace ed::display {

std::wstring autostartCommand(const std::wstring& executable) { return L"\"" + executable + L"\" --autostart"; }

bool autostartEnabled(const std::wstring& key) {
  return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), kAutostartValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
         ERROR_SUCCESS;
}

bool setAutostart(bool on, const std::wstring& executable, const std::wstring& key) {
  if (!on) {
    const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), kAutostartValue);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
  }
  if (executable.empty()) return false;
  const std::wstring command = autostartCommand(executable);
  return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), kAutostartValue, REG_SZ, command.c_str(),
                         static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

}  // namespace ed::display
