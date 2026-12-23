// SPDX-License-Identifier: GPL-3.0-only
#include "autostart.h"

#include <windows.h>

namespace ed::host {

std::wstring autostartCommand() {
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return L"\"" + path + L"\" --autostart";
}

bool autostartEnabled(const wchar_t* key) {
  return RegGetValueW(HKEY_CURRENT_USER, key, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

bool setAutostartEnabled(bool on, const wchar_t* key) {
  if (on) {
    const std::wstring command = autostartCommand();
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, kRunValue, REG_SZ, command.c_str(),
                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
  }
  const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, key, kRunValue);
  return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

}  // namespace ed::host
