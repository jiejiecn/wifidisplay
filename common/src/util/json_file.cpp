// SPDX-License-Identifier: GPL-3.0-only
#include "ed/util/json_file.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <system_error>
#include <vector>

namespace ed::util {
namespace {

namespace fs = std::filesystem;

std::string dumpLine(const nlohmann::json& v, int indent) {
    return v.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string timestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d%02d%02d-%02d%02d%02d-%03d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms));
    return buf;
}

// <prefix>-<digit>...jsonl: a prefix "host" must not claim the files of "host-probe".
bool isLogOf(const fs::path& file, const std::string& prefix) {
    const std::wstring name = file.filename().wstring();
    const std::wstring head = fs::path(prefix).wstring() + L"-";
    return name.size() > head.size() && name.compare(0, head.size(), head) == 0 && name[head.size()] >= L'0' &&
           name[head.size()] <= L'9' && file.extension() == ".jsonl";
}

void prune(const fs::path& dir, const std::string& prefix, std::size_t keep) {
    std::error_code ec;
    std::vector<fs::path> logs;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (isLogOf(it->path(), prefix)) logs.push_back(it->path());
    if (logs.size() <= keep) return;
    std::sort(logs.begin(), logs.end());  // the names order by time
    for (std::size_t i = 0; i < logs.size() - keep; ++i) fs::remove(logs[i], ec);
}

}  // namespace

std::optional<nlohmann::json> loadJson(const fs::path& path) {
    try {
        std::string text;
        {
            std::ifstream in(path, std::ios::binary);
            if (!in) return std::nullopt;
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (in.bad()) return std::nullopt;
        }
        nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
        if (!value.is_discarded()) return value;
        fs::path bad = path;
        bad += ".bad";
        std::error_code ec;
        fs::rename(path, bad, ec);
    } catch (...) {
    }
    return std::nullopt;
}

bool saveJson(const fs::path& path, const nlohmann::json& value) {
    try {
        std::error_code ec;
        if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
        static std::atomic<unsigned> counter{0};
        fs::path temp = path;
        temp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(counter.fetch_add(1)) + ".tmp";
        bool written = false;
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << dumpLine(value, 2) << '\n';
            out.close();
            written = !out.fail();
        }
        if (written) {
            fs::rename(temp, path, ec);  // replaces an existing file
            if (!ec) return true;
        }
        fs::remove(temp, ec);
    } catch (...) {
    }
    return false;
}

JsonlWriter::JsonlWriter(const fs::path& dir, const std::string& prefix, int keepFiles) {
    try {
        std::error_code ec;
        fs::create_directories(dir, ec);
        const fs::path file = dir / (prefix + "-" + timestamp() + ".jsonl");
        out_.open(file, std::ios::binary | std::ios::app);
        if (!out_) return;
        path_ = file;
        prune(dir, prefix, static_cast<std::size_t>(std::max(keepFiles, 1)));
    } catch (...) {
    }
}

void JsonlWriter::write(const nlohmann::json& value) {
    try {
        const std::string line = dumpLine(value, -1);
        std::lock_guard lock(mutex_);
        if (!out_.is_open()) return;
        out_ << line << '\n';
        out_.flush();
    } catch (...) {
    }
}

}  // namespace ed::util
