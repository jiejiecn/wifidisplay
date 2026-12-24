// SPDX-License-Identifier: GPL-3.0-only
#include "mock_scene.h"

#include <algorithm>

namespace ed::host {
namespace {
const wchar_t* const kLongName = L"客厅里那台名字特别特别长的超大尺寸安卓智能电视机（二号）";
const wchar_t* const kLongError = L"这台屏幕没有回应，请确认它已打开无线扩展屏，并且和这台电脑连着同一个网络";
}  // namespace

SceneViewModel::SceneViewModel(const MockOptions& mock, const SceneOptions& scene)
    : MockHostViewModel(mock), list_(MockHostViewModel::screens()), scene_(scene) {
  for (const wchar_t* name : {L"会议室投影", L"前台看板"}) {
    if (scene.screens <= static_cast<int>(list_.size())) break;
    ScreenInfo c = list_.back();
    c.id = static_cast<int>(list_.size()) + 1;
    c.name = name;
    c.typeLabel = L"安卓电视";
    c.state = ScreenState::Disconnected;
    c.ready = false;
    list_.push_back(c);
  }
  if (scene.screens >= 0 && static_cast<size_t>(scene.screens) < list_.size())
    list_.resize(static_cast<size_t>(scene.screens));

  for (size_t i = 0; i < list_.size(); ++i) {
    ScreenInfo& s = list_[i];
    if (scene.longName) s.name = kLongName;
    s.removable = scene.removable;
    const std::wstring& c = scene.screenCase;
    // With several screens only an error goes to all of them.
    if (i > 0 && c != L"error") continue;
    if (c == L"online") {
      s.state = ScreenState::Disconnected;
      s.subtitle = L"已配对 · 上次连接 刚刚";
      s.ready = true;
    } else if (c == L"disconnected" || c == L"needs-pairing" || c == L"error") {
      s.state = ScreenState::Disconnected;
      s.subtitle = L"已配对 · 上次连接 刚刚";
      if (c == L"needs-pairing") {
        s.needsPairing = true;
        s.ready = false;
        s.error = L"配对信息已经失效，请重新输入屏幕上的数字";
      }
      if (c == L"error") s.error = kLongError;
    } else if (c == L"reconnecting") {
      s.state = ScreenState::Reconnecting;
      s.note = L"连接中断了，正在重新连接…";
    }
  }
}

void SceneViewModel::updateScreen(const ScreenInfo& s) {
  for (auto& e : list_)
    if (e.id == s.id) e = s;
}

void SceneViewModel::setState(int id, ScreenState state) {
  for (auto& e : list_)
    if (e.id == id) {
      e.state = state;
      e.subtitle = state == ScreenState::Connected ? L"已配对 · 刚刚连接" : L"已配对 · 上次连接 刚刚";
      e.error.clear();
      e.note.clear();
    }
}
void SceneViewModel::connect(int id) { setState(id, ScreenState::Connected); }
void SceneViewModel::disconnect(int id) { setState(id, ScreenState::Disconnected); }

void SceneViewModel::remove(int id) {
  std::erase_if(list_, [id](const ScreenInfo& s) { return s.id == id; });
}

std::vector<NearbyScreen> SceneViewModel::nearby() const {
  if (scene_.noNearby) return {};
  auto list = MockHostViewModel::nearby();
  if (scene_.longName && !list.empty()) list.front().name = kLongName;
  return list;
}

PairDialogState SceneViewModel::pairDialog() const {
  PairDialogState state = MockHostViewModel::pairDialog();
  if (!scene_.digits.empty() && state.serial == 0) state.digits = scene_.digits;
  if (scene_.longName) state.name = kLongName;
  if (!scene_.dialogError.empty() && state.serial == 0) state.error = scene_.dialogError;
  return state;
}

IHostViewModel::ConnectStatus SceneViewModel::connectStatus() const {
  if (scene_.addressError.empty()) return {};
  return {false, true, scene_.addressError};
}

}  // namespace ed::host
