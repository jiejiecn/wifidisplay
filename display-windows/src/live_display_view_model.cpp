// SPDX-License-Identifier: GPL-3.0-only
#include "live_display_view_model.h"

#include <windows.h>

#include <algorithm>
#include <cstdlib>

#include "ed/display/autostart.h"
#include "ed/util/json_file.h"

namespace ed::display {

std::filesystem::path dataDirectory() {
  wchar_t buffer[1024];
  DWORD n = GetEnvironmentVariableW(L"ED_DATA_DIR", buffer, 1024);
  if (n > 0 && n < 1024) return buffer;
  n = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 1024);
  if (n > 0 && n < 1024) return std::filesystem::path(buffer) / L"ExtendedDisplay";
  return L"ExtendedDisplay";
}

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<std::size_t>(std::max(n, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string narrow(const std::wstring& s) {
  if (s.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(std::max(n, 0)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
  return out;
}

namespace {

std::wstring executablePath() {
  std::wstring path(32768, L'\0');
  const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  path.resize(n < path.size() ? n : 0);
  return path;
}

std::wstring computerName() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
  return GetComputerNameW(name, &n) ? std::wstring(name, n) : std::wstring(L"显示端");
}

}  // namespace

LiveDisplayViewModel::LiveDisplayViewModel(const std::filesystem::path& directory) : adapters_(enumerateAdapters()) {
  settings_.autoStart = false;
  settings_.autoConnect = true;
  settings_.deviceName = computerName();
  runtime_ = {};
  if (!directory.empty()) {
    file_ = directory / L"display.json";
    load();
    settings_.autoStart = autostartEnabled();
  }
}

void LiveDisplayViewModel::load() {
  const auto json = util::loadJson(file_);
  if (json && json->is_object()) {
    const auto flag = [&](const char* key, bool& out) {
      const auto it = json->find(key);
      if (it != json->end() && it->is_boolean()) out = it->get<bool>();
    };
    const auto text = [&](const char* key) {
      const auto it = json->find(key);
      return it != json->end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    flag("fullscreen", settings_.fullscreen);
    flag("showDebug", settings_.showDebug);
    flag("vsync", settings_.vsync);
    flag("autoConnect", settings_.autoConnect);
    if (const auto name = text("deviceName"); !name.empty()) settings_.deviceName = widen(name);
    settings_.decoder = codec::sanitizeDecoder(codec::decoderKindFromId(text("decoder")), !adapters_.empty());
    savedGpu_ = widen(text("gpu"));
    for (std::size_t i = 0; i < adapters_.size(); ++i)
      if (adapters_[i].name == savedGpu_) {
        settings_.gpuIndex = static_cast<int>(i) + 1;
        break;
      }
  }
}

void LiveDisplayViewModel::save() const {
  if (file_.empty()) return;
  util::saveJson(file_, {{"deviceName", narrow(settings_.deviceName)},
                         {"autoConnect", settings_.autoConnect},
                         {"fullscreen", settings_.fullscreen},
                         {"showDebug", settings_.showDebug},
                         {"vsync", settings_.vsync},
                         {"decoder", std::string(codec::toId(settings_.decoder))},
                         {"gpu", narrow(savedGpu_)}});
}

void LiveDisplayViewModel::setSettings(const DisplaySettings& s) {
  if (s.gpuIndex != settings_.gpuIndex) {
    const auto i = static_cast<std::size_t>(s.gpuIndex);
    savedGpu_ = (i > 0 && i <= adapters_.size()) ? adapters_[i - 1].name : std::wstring();
  }
  const bool wasAutoStart = settings_.autoStart;
  settings_ = s;
  // An empty directory (screenshots) never touches the registry.
  if (!file_.empty() && s.autoStart != wasAutoStart) {
    autoStartError_ = setAutostart(s.autoStart, executablePath()) ? L"" : L"没有改成功，系统不允许修改开机启动项";
    settings_.autoStart = autostartEnabled();
  }
  save();
  if (onSettingsChanged) onSettingsChanged();
}

bool LiveDisplayViewModel::reloadAutoStart() {
  if (file_.empty()) return false;
  const bool now = autostartEnabled();
  if (now == settings_.autoStart) return false;
  settings_.autoStart = now;
  autoStartError_.clear();
  return true;
}

std::vector<std::wstring> LiveDisplayViewModel::gpuChoices() const {
  std::vector<std::wstring> out{L"自动选择"};
  for (const auto& a : adapters_) out.push_back(a.name);
  return out;
}

DecodeConfig LiveDisplayViewModel::decodeConfig() const {
  DecodeConfig c;
  c.decoder = settings_.decoder;
  const auto i = static_cast<std::size_t>(settings_.gpuIndex);
  if (i > 0 && i <= adapters_.size()) c.gpu = adapters_[i - 1].luid;
  return c;
}

}  // namespace ed::display
