// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ed/log/log.h"

namespace {
struct Capture {
  std::vector<std::pair<ed::log::Level, std::string>> lines;
};
}  // namespace

TEST(Log, LevelFilterAndFormatting) {
  Capture cap;
  std::mutex m;
  ed::log::setSink([&](ed::log::Level l, std::string_view s) {
    std::lock_guard g(m);
    cap.lines.emplace_back(l, std::string(s));
  });
  ed::log::setLevel(ed::log::Level::Warn);
  ed::log::info("hidden {}", 1);
  ed::log::warn("frame {} dropped ({:.1f}%)", 7, 2.5);
  ed::log::error("boom");
  ASSERT_EQ(cap.lines.size(), 2u);
  EXPECT_EQ(cap.lines[0].first, ed::log::Level::Warn);
  EXPECT_EQ(cap.lines[0].second, "frame 7 dropped (2.5%)");
  EXPECT_EQ(cap.lines[1].second, "boom");
  ed::log::setLevel(ed::log::Level::Off);
  ed::log::error("silent");
  EXPECT_EQ(cap.lines.size(), 2u);
  ed::log::setLevel(ed::log::Level::Info);
  ed::log::setSink(nullptr);
}

TEST(Log, ThreadSafeConcurrentWrites) {
  std::atomic<int> n{0};
  ed::log::setSink([&](ed::log::Level, std::string_view) { ++n; });
  ed::log::setLevel(ed::log::Level::Debug);
  std::vector<std::thread> ts;
  for (int t = 0; t < 4; ++t)
    ts.emplace_back([] {
      for (int i = 0; i < 500; ++i) ed::log::debug("t {}", i);
    });
  for (auto& t : ts) t.join();
  EXPECT_EQ(n.load(), 2000);
  ed::log::setLevel(ed::log::Level::Info);
  ed::log::setSink(nullptr);
}
