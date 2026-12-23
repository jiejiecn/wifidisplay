// SPDX-License-Identifier: GPL-3.0-only
// Settings files and JSONL logs (docs/02-architecture.md section 3.2, 设置与日志). Standard library and
// nlohmann-json only; none of these functions throws.
#pragma once

#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace ed::util {

// nullopt when the file is missing or cannot be read. A file that is not valid JSON is renamed to
// <name>.bad (replacing an older one) and also gives nullopt.
std::optional<nlohmann::json> loadJson(const std::filesystem::path& path);

// Writes a temporary file next to `path` and replaces `path` with it in one step; creates the
// directories. False on failure, and `path` is then unchanged. Invalid UTF-8 is replaced.
bool saveJson(const std::filesystem::path& path, const nlohmann::json& value);

// One log file of one JSON value per line, named <prefix>-YYYYMMDD-HHMMSS-mmm.jsonl (local time).
// Opening it deletes the oldest files of the same prefix, so that keepFiles remain including the new
// one. write() is thread safe and flushes every line. If the file cannot be created, write() does nothing.
class JsonlWriter {
 public:
    JsonlWriter(const std::filesystem::path& dir, const std::string& prefix, int keepFiles = 10);
    void write(const nlohmann::json& value);
    // Empty when no file could be opened.
    const std::filesystem::path& path() const { return path_; }

 private:
    std::mutex mutex_;
    std::ofstream out_;
    std::filesystem::path path_;
};

}  // namespace ed::util
