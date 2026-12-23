// SPDX-License-Identifier: GPL-3.0-only
#include "ed/log/log.h"

#include <atomic>
#include <iostream>
#include <memory>
#include <mutex>

namespace ed::log {
namespace {
std::mutex g_mutex;
std::shared_ptr<const Sink> g_sink;  // null = default stderr sink
std::atomic<int> g_level{static_cast<int>(Level::Info)};
}  // namespace

const char* toString(Level l) {
  switch (l) {
    case Level::Trace: return "TRACE";
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO";
    case Level::Warn: return "WARN";
    case Level::Error: return "ERROR";
    case Level::Off: return "OFF";
  }
  return "?";
}

void setSink(Sink sink) {
  std::lock_guard lock(g_mutex);
  g_sink = sink ? std::make_shared<const Sink>(std::move(sink)) : nullptr;
}
void setLevel(Level level) { g_level.store(static_cast<int>(level)); }
Level level() { return static_cast<Level>(g_level.load()); }
bool enabled(Level l) { return l != Level::Off && static_cast<int>(l) >= g_level.load(); }

void write(Level l, std::string_view message) {
  if (!enabled(l)) return;
  std::shared_ptr<const Sink> sink;
  {
    std::lock_guard lock(g_mutex);
    sink = g_sink;
  }
  if (sink) {
    (*sink)(l, message);
    return;
  }
  const std::string line = std::format("[{}] {}\n", toString(l), message);
  std::lock_guard lock(g_mutex);  // serialise default-sink output
  std::cerr << line;
}

}  // namespace ed::log
