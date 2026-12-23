// SPDX-License-Identifier: GPL-3.0-only
// DPAPI, identity.json and the trust list.
#include <gtest/gtest.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <filesystem>
#include <fstream>

#include "ed/net/identity.h"
#include "ed/net/random.h"
#include "ed/net/secret_store.h"
#include "ed/net/trust_store.h"
#include "ed/util/json_file.h"

using namespace ed::net;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        std::uint8_t b[8];
        randomBytes(b);
        std::string name = "ed-stores-";
        for (const auto v : b) name += std::to_string(v);
        path = fs::temp_directory_path() / name;
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary) << text;
}

TrustedPeer peer(const std::string& id, std::uint8_t key) {
    TrustedPeer p;
    p.id = id;
    p.name = "name of " + id;
    p.publicKey.fill(key);
    return p;
}

}  // namespace

TEST(SecretStore, RoundTripAndDamage) {
    const std::vector<std::uint8_t> secret = {1, 2, 3, 4, 5};
    const auto blob = protectSecret(secret);
    ASSERT_TRUE(blob);
    EXPECT_NE(*blob, secret);
    EXPECT_EQ(unprotectSecret(*blob), secret);
    auto bad = *blob;
    bad[bad.size() / 2] ^= 1;
    EXPECT_FALSE(unprotectSecret(bad));
    EXPECT_FALSE(unprotectSecret({}));
}

TEST(Identity, CreatedOnceThenLoaded) {
    TempDir dir;
    const auto first = loadOrCreateIdentity(dir.path / "sub");
    ASSERT_TRUE(first);
    EXPECT_EQ(first->deviceId.size(), 36u);
    EXPECT_EQ(first->deviceId[14], '4');
    const auto again = loadOrCreateIdentity(dir.path / "sub");
    ASSERT_TRUE(again);
    EXPECT_EQ(again->deviceId, first->deviceId);
    EXPECT_EQ(again->key.seed(), first->key.seed());
    // The seed is not in the file in the clear.
    const auto json = ed::util::loadJson(dir.path / "sub" / "identity.json");
    ASSERT_TRUE(json);
#ifdef _WIN32
    EXPECT_GT((*json)["key"].get<std::string>().size(), 100u);
#else
    // Not encrypted on macOS (ADR-008): only this user may read it.
    EXPECT_EQ(fs::status(dir.path / "sub").permissions(), fs::perms::owner_all);
    EXPECT_EQ(fs::status(dir.path / "sub" / "identity.json").permissions(),
              fs::perms::owner_read | fs::perms::owner_write);
#endif
    EXPECT_FALSE(json->contains("name"));
}

TEST(Identity, DamagedFileIsBackedUpAndReplaced) {
    for (const std::string damaged :
         {"not json", "{}", "[1]", R"({"id":"x","key":"????"})", R"({"id":"x","key":"AAAA"})"}) {
        TempDir dir;
        write(dir.path / "identity.json", damaged);
        const auto identity = loadOrCreateIdentity(dir.path);
        ASSERT_TRUE(identity) << damaged;
        EXPECT_TRUE(fs::exists(dir.path / "identity.json.bad")) << damaged;
        EXPECT_EQ(loadOrCreateIdentity(dir.path)->deviceId, identity->deviceId);
    }
}

TEST(Identity, UnreadableFileIsLeftAlone) {
    TempDir dir;
    ASSERT_TRUE(loadOrCreateIdentity(dir.path));
    const auto file = dir.path / "identity.json";
#ifdef _WIN32
    const HANDLE lock =
        CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    ASSERT_NE(lock, INVALID_HANDLE_VALUE);
#else
    if (geteuid() == 0) GTEST_SKIP() << "root reads any file";
    fs::permissions(file, fs::perms::none);
#endif
    std::string error;
    EXPECT_FALSE(loadOrCreateIdentity(dir.path, &error));
    EXPECT_FALSE(error.empty());
#ifdef _WIN32
    CloseHandle(lock);
#else
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
#endif
    EXPECT_FALSE(fs::exists(dir.path / "identity.json.bad"));
}

TEST(TrustStore, AddFindTouchRemovePersist) {
    TempDir dir;
    const auto file = dir.path / "trust.json";
    TrustStore store(file);
    EXPECT_TRUE(store.peers().empty());
    EXPECT_FALSE(store.only());
    ASSERT_TRUE(store.add(peer("a", 1)));
    ASSERT_TRUE(store.add(peer("b", 2)));
    ASSERT_TRUE(store.add(peer("a", 3)));  // replaces
    EXPECT_EQ(store.peers().size(), 2u);
    ASSERT_TRUE(store.touch("b", "192.168.1.9"));
    EXPECT_FALSE(store.touch("zz"));

    TrustStore loaded(file);
    ASSERT_EQ(loaded.peers().size(), 2u);
    EXPECT_EQ(loaded.find("a")->publicKey, peer("a", 3).publicKey);
    EXPECT_GT(loaded.find("a")->firstPaired, 0);
    EXPECT_GT(loaded.find("b")->lastSeen, 0);
    EXPECT_EQ(loaded.find("b")->lastAddress, "192.168.1.9");
    EXPECT_EQ(loaded.find("b")->name, "name of b");
    EXPECT_TRUE(loaded.remove("a"));
    EXPECT_FALSE(loaded.remove("a"));
    EXPECT_FALSE(TrustStore(file).find("a"));

    ASSERT_TRUE(loaded.setOnly(peer("owner", 4)));
    TrustStore owner(file);
    ASSERT_EQ(owner.peers().size(), 1u);
    EXPECT_EQ(owner.only()->id, "owner");
}

TEST(TrustStore, DamagedEntriesAreBackedUp) {
    TempDir dir;
    const auto file = dir.path / "trust.json";
    write(file, R"([{"id":"a","name":"n","key":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="},)"
                R"({"id":"b"}, 5])");
    TrustStore store(file);
    EXPECT_EQ(store.peers().size(), 1u);
    EXPECT_TRUE(fs::exists(dir.path / "trust.json.bad"));
    write(file, "{{{");
    TrustStore broken(file);
    EXPECT_TRUE(broken.peers().empty());
    EXPECT_TRUE(broken.add(peer("c", 1)));
}
