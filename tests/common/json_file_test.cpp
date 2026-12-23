// SPDX-License-Identifier: GPL-3.0-only
#include "ed/util/json_file.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using ed::util::JsonlWriter;
using ed::util::loadJson;
using ed::util::saveJson;

namespace {

class JsonFile : public ::testing::Test {
 protected:
    void SetUp() override {
        dir_ = fs::temp_directory_path() /
               ("ed-json-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }
    static std::string read(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    std::size_t files(const fs::path& d) const {
        std::size_t n = 0;
        for (const auto& e : fs::directory_iterator(d)) n += e.is_regular_file() ? 1 : 0;
        return n;
    }
    fs::path dir_;
};

TEST_F(JsonFile, MissingFileIsNullopt) {
    EXPECT_FALSE(loadJson(dir_ / "none.json"));
    EXPECT_FALSE(fs::exists(dir_ / "none.json.bad"));
}

TEST_F(JsonFile, SaveCreatesDirectoriesReplacesAndLeavesNoTemporary) {
    const fs::path p = dir_ / L"中文" / "deeper" / "host.json";
    ASSERT_TRUE(saveJson(p, {{"a", 1}}));
    ASSERT_TRUE(saveJson(p, {{"a", 2}, {"name", "客厅电视"}}));
    const auto v = loadJson(p);
    ASSERT_TRUE(v);
    EXPECT_EQ((*v)["a"], 2);
    EXPECT_EQ((*v)["name"], "客厅电视");
    EXPECT_EQ(files(p.parent_path()), 1u);
}

TEST_F(JsonFile, CorruptFileIsRenamed) {
    const fs::path p = dir_ / "host.json";
    std::ofstream(p) << "{ not json";
    EXPECT_FALSE(loadJson(p));
    EXPECT_FALSE(fs::exists(p));
    EXPECT_EQ(read(dir_ / "host.json.bad"), "{ not json");
    std::ofstream(p) << "";  // a second corrupt file replaces the backup
    EXPECT_FALSE(loadJson(p));
    EXPECT_EQ(read(dir_ / "host.json.bad"), "");
}

TEST_F(JsonFile, SaveFailsWithoutThrowing) {
    const fs::path blocker = dir_ / "file";
    std::ofstream(blocker) << "x";
    EXPECT_FALSE(saveJson(blocker / "host.json", {{"a", 1}}));
    EXPECT_TRUE(saveJson(dir_ / "utf8.json", {{"bad", std::string("\xff\xfe")}}));
}

TEST_F(JsonFile, JsonlWritesLinesAtOnceFromSeveralThreads) {
    JsonlWriter w(dir_ / "logs", "host");
    ASSERT_FALSE(w.path().empty());
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&w, t] {
            for (int i = 0; i < 100; ++i) w.write({{"t", t}, {"i", i}});
        });
    for (auto& t : threads) t.join();
    std::ifstream in(w.path());  // while the writer is still open
    std::string line;
    int lines = 0;
    while (std::getline(in, line)) {
        EXPECT_FALSE(nlohmann::json::parse(line, nullptr, false).is_discarded());
        ++lines;
    }
    EXPECT_EQ(lines, 400);
}

TEST_F(JsonFile, JsonlKeepsTheNewestFilesOfItsPrefix) {
    for (int i = 0; i < 5; ++i) std::ofstream(dir_ / ("host-2000010" + std::to_string(i) + "-000000-000.jsonl")) << "{}\n";
    std::ofstream(dir_ / "host-probe-20000101-000000-000.jsonl") << "{}\n";
    std::ofstream(dir_ / "display-20000101-000000-000.jsonl") << "{}\n";
    JsonlWriter w(dir_, "host", 3);
    EXPECT_TRUE(fs::exists(w.path()));
    EXPECT_FALSE(fs::exists(dir_ / "host-20000102-000000-000.jsonl"));
    EXPECT_TRUE(fs::exists(dir_ / "host-20000103-000000-000.jsonl"));
    EXPECT_TRUE(fs::exists(dir_ / "host-20000104-000000-000.jsonl"));
    EXPECT_TRUE(fs::exists(dir_ / "host-probe-20000101-000000-000.jsonl"));
    EXPECT_TRUE(fs::exists(dir_ / "display-20000101-000000-000.jsonl"));
}

}  // namespace
