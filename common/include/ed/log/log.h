// SPDX-License-Identifier: GPL-3.0-only
// Minimal thread-safe leveled logger with a pluggable sink.
#pragma once

#include <format>
#include <functional>
#include <string>
#include <string_view>

namespace ed::log {

enum class Level : int { Trace = 0, Debug, Info, Warn, Error, Off };

using Sink = std::function<void(Level, std::string_view message)>;

const char* toString(Level l);

// Default sink writes "[LEVEL] message" lines to std::cerr; default level is Info.
// setSink(nullptr) restores the default; use a sink that does nothing to silence output.
void setSink(Sink sink);
void setLevel(Level level);
Level level();
bool enabled(Level l);

void write(Level l, std::string_view message);

// MSVC 14.33 in /std:c++20 mode does not provide std::format_string, so the format string is a
// runtime std::string_view (no compile-time check). A bad format string never throws out of the
// logger: the raw format string is logged instead.
template <class... Args> using FormatString = std::string_view;
template <class... Args>
void log(Level l, FormatString<Args...> fmt, Args&&... args) {
  if (!enabled(l)) return;
  try {
    write(l, std::vformat(fmt, std::make_format_args(args...)));
  } catch (const std::format_error&) {
    write(l, fmt);
  }
}

template <class... Args> void trace(FormatString<Args...> f, Args&&... a) { log(Level::Trace, f, std::forward<Args>(a)...); }
template <class... Args> void debug(FormatString<Args...> f, Args&&... a) { log(Level::Debug, f, std::forward<Args>(a)...); }
template <class... Args> void info(FormatString<Args...> f, Args&&... a) { log(Level::Info, f, std::forward<Args>(a)...); }
template <class... Args> void warn(FormatString<Args...> f, Args&&... a) { log(Level::Warn, f, std::forward<Args>(a)...); }
template <class... Args> void error(FormatString<Args...> f, Args&&... a) { log(Level::Error, f, std::forward<Args>(a)...); }

}  // namespace ed::log
