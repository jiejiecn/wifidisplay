// SPDX-License-Identifier: GPL-3.0-only
// The screen service without the service: protocol, pipe server and pipe client on a pipe of the test's own,
// with devices that are only counted. Needs no elevation and changes nothing on the system.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "ed/host/screen_client.h"
#include "ed/host/screen_server.h"

using namespace ed::screens;
using namespace std::chrono_literals;

namespace {

std::atomic<int> gAlive[kSlotCount];

int alive() { return gAlive[0] + gAlive[1]; }

struct FakeDevice : ScreenDevice {
    explicit FakeDevice(std::uint32_t s) : slot(s) { ++gAlive[slot]; }
    ~FakeDevice() override { --gAlive[slot]; }
    std::uint32_t slot;
};

struct FakeFactory : ScreenDeviceFactory {
    std::unique_ptr<ScreenDevice> create(std::uint32_t slot, HANDLE stop, std::uint32_t& error) override {
        ++creations;
        if (hang) WaitForSingleObject(stop, 20'000);
        if (fail) {
            error = 0x80070005;
            return nullptr;
        }
        return std::make_unique<FakeDevice>(slot);
    }
    std::atomic<int> creations{0};
    std::atomic<bool> fail{false}, hang{false};
};

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds timeout = 3000ms) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

class ScreenService : public ::testing::Test {
protected:
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const std::string name = info->name();
        options.pipeName = L"\\\\.\\pipe\\ed-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                           std::wstring(name.begin(), name.end());
        // The test is the pipe's creator and needs further instances of it, which the service gets as SYSTEM.
        options.sddl = std::wstring(kPipeSddl) + L"(A;;GA;;;OW)";
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    void TearDown() override {
        end();
        EXPECT_EQ(alive(), 0);
        CloseHandle(stop);
    }

    void start() {
        ResetEvent(stop);
        std::promise<void> listening;
        auto ready = listening.get_future();
        options.listening = [&listening] { listening.set_value(); };
        server = std::async(std::launch::async, [this] { return runServer(options, factory, stop); });
        ASSERT_EQ(ready.wait_for(5s), std::future_status::ready);
    }
    DWORD end() {
        if (!server.valid()) return 0;
        SetEvent(stop);
        EXPECT_EQ(server.wait_for(5s), std::future_status::ready) << "the server does not stop";
        return server.get();
    }

    ClientOptions client() const {
        ClientOptions c;
        c.pipeName = options.pipeName;
        c.start = [] {};
        c.trust = [](HANDLE) { return true; };
        c.connectTimeoutMs = 3000;
        c.requestTimeoutMs = 3000;
        return c;
    }
    // A client that says whatever it likes.
    HANDLE raw() const {
        WaitNamedPipeW(options.pipeName.c_str(), 2000);
        return CreateFileW(options.pipeName.c_str(), kPipeClientAccess, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    static void send(HANDLE pipe, const void* data, DWORD size) {
        DWORD written = 0;
        WriteFile(pipe, data, size, &written, nullptr);
    }
    // True when the server has ended the connection.
    static bool dropped(HANDLE pipe) {
        return eventually([pipe] { return !PeekNamedPipe(pipe, nullptr, 0, nullptr, nullptr, nullptr); });
    }

    ServerOptions options;
    FakeFactory factory;
    HANDLE stop = nullptr;
    std::future<DWORD> server;
};

} // namespace

TEST(ScreenProtocol, RoundTrip) {
    for (const Request r : {Request{Command::Create, 1}, Request{Command::Remove, 0}, Request{Command::Query}}) {
        const auto back = decodeRequest(encode(r));
        ASSERT_TRUE(back);
        EXPECT_EQ(back->command, r.command);
        EXPECT_EQ(back->slot, r.slot);
        EXPECT_EQ(back->version, kProtocolVersion);
    }
    const auto reply = decodeReply(encode(Reply{Status::Failed, 0x80070005, 3}));
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->status, Status::Failed);
    EXPECT_EQ(reply->detail, 0x80070005u);
    EXPECT_EQ(reply->slots, 3u);
}

TEST(ScreenProtocol, RejectsAnythingElse) {
    const Message good = encode(Request{Command::Create, 0});
    auto with = [&good](std::size_t at, std::uint8_t value) {
        Message m = good;
        m[at] = value;
        return decodeRequest(m).has_value();
    };
    EXPECT_FALSE(with(0, 'x'));  // magic
    EXPECT_FALSE(with(6, 0));    // command
    EXPECT_FALSE(with(6, 4));
    EXPECT_FALSE(with(7, 1));
    EXPECT_FALSE(with(8, 2));    // slot
    EXPECT_FALSE(with(11, 0x80));
    EXPECT_FALSE(with(12, 1));   // reserved
    EXPECT_FALSE(decodeRequest(encode(Request{Command::Query, 1})));
    std::vector<std::uint8_t> longer(good.begin(), good.end());
    longer.push_back(0);
    EXPECT_FALSE(decodeRequest(longer));
    EXPECT_FALSE(decodeRequest({good.data(), good.size() - 1}));
    EXPECT_FALSE(decodeRequest({}));
    const auto other = decodeRequest(encode(Request{Command::Create, 0, 7}));
    ASSERT_TRUE(other);
    EXPECT_EQ(other->version, 7);
    Message reply = encode(Reply{});
    reply[6] = 4;
    EXPECT_FALSE(decodeReply(reply));
}

TEST_F(ScreenService, CreatesAndRemovesForItsClient) {
    start();
    ScreenClient c(client());
    ClientError error;
    ASSERT_TRUE(c.connect(error)) << toString(error);
    auto reply = c.request(Command::Create, 0);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->slots, 1u);
    reply = c.request(Command::Create, 0); // already there
    EXPECT_EQ(factory.creations, 1);
    reply = c.request(Command::Create, 1);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->slots, 3u);
    reply = c.request(Command::Remove, 0);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->slots, 2u);
    EXPECT_EQ(gAlive[0], 0);
    EXPECT_EQ(gAlive[1], 1);
    c.close();
    EXPECT_TRUE(eventually([] { return alive() == 0; })) << "the screens stay without a client";
}

TEST_F(ScreenService, ReportsAFailedCreation) {
    factory.fail = true;
    start();
    ScreenClient c(client());
    ClientError error;
    ASSERT_TRUE(c.connect(error));
    const auto reply = c.request(Command::Create, 1);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->status, Status::Failed);
    EXPECT_EQ(reply->detail, 0x80070005u);
    EXPECT_EQ(reply->slots, 0u);
}

TEST_F(ScreenService, ASecondClientIsToldItIsInUse) {
    start();
    ScreenClient first(client()), second(client());
    ClientError error;
    ASSERT_TRUE(first.connect(error));
    ASSERT_TRUE(first.request(Command::Create, 0));
    for (int i = 0; i < 5; ++i) {
        EXPECT_FALSE(second.connect(error));
        EXPECT_EQ(error, ClientError::InUse);
    }
    EXPECT_EQ(alive(), 1);
    ASSERT_TRUE(first.request(Command::Query));
    first.close();
    ASSERT_TRUE(eventually([&] { return second.connect(error); }));
    EXPECT_EQ(alive(), 0);
}

TEST_F(ScreenService, MalformedInputEndsTheConnectionAndItsScreens) {
    start();
    const Message create = encode(Request{Command::Create, 0});
    std::vector<std::uint8_t> big(4096, 0xab);
    std::vector<std::uint8_t> padded(create.begin(), create.end());
    padded.resize(17);
    const std::vector<std::vector<std::uint8_t>> inputs{
        {1, 2, 3}, padded, big, std::vector<std::uint8_t>(16, 0), {create.begin(), create.end() - 1}};
    for (const auto& input : inputs) {
        const HANDLE pipe = raw();
        ASSERT_NE(pipe, INVALID_HANDLE_VALUE);
        send(pipe, create.data(), static_cast<DWORD>(create.size()));
        Message reply{};
        DWORD read = 0;
        ASSERT_TRUE(ReadFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &read, nullptr));
        EXPECT_EQ(alive(), 1);
        send(pipe, input.data(), static_cast<DWORD>(input.size()));
        EXPECT_TRUE(dropped(pipe)) << input.size() << " bytes";
        EXPECT_TRUE(eventually([] { return alive() == 0; }));
        CloseHandle(pipe);
    }
    EXPECT_EQ(factory.creations, static_cast<int>(inputs.size()));
}

TEST_F(ScreenService, AnotherVersionIsAnsweredAndDropped) {
    start();
    const HANDLE pipe = raw();
    const Message request = encode(Request{Command::Create, 0, 9});
    send(pipe, request.data(), static_cast<DWORD>(request.size()));
    Message bytes{};
    DWORD read = 0;
    ASSERT_TRUE(ReadFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr));
    const auto reply = decodeReply(bytes);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->status, Status::BadVersion);
    EXPECT_TRUE(dropped(pipe));
    EXPECT_EQ(factory.creations, 0);
    CloseHandle(pipe);
}

TEST_F(ScreenService, SilentConnectionsDoNotKeepAClientOut) {
    options.firstRequestMs = 300;
    start();
    std::vector<HANDLE> silent;
    for (int i = 0; i < 4; ++i) silent.push_back(raw());
    ScreenClient c(client());
    ClientError error;
    EXPECT_TRUE(c.connect(error)) << toString(error);
    for (const HANDLE pipe : silent) CloseHandle(pipe);
}

TEST_F(ScreenService, StopsAtOnceWhateverTheClientsDo) {
    start();
    ScreenClient owner(client());
    ClientError error;
    ASSERT_TRUE(owner.connect(error));
    ASSERT_TRUE(owner.request(Command::Create, 0));
    const HANDLE silent = raw();
    // Asks and asks and never reads the answers.
    const HANDLE flood = raw();
    DWORD mode = PIPE_NOWAIT;
    SetNamedPipeHandleState(flood, &mode, nullptr, nullptr);
    const Message query = encode(Request{Command::Query});
    for (int i = 0; i < 2000; ++i) send(flood, query.data(), static_cast<DWORD>(query.size()));
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(end(), ERROR_SUCCESS);
    EXPECT_LT(std::chrono::steady_clock::now() - before, 2s);
    EXPECT_EQ(alive(), 0);
    CloseHandle(silent);
    CloseHandle(flood);
}

TEST_F(ScreenService, StopCancelsACreationAndTheClientGivesUp) {
    factory.hang = true;
    start();
    ClientOptions o = client();
    o.requestTimeoutMs = 300;
    ScreenClient c(o);
    ClientError error;
    ASSERT_TRUE(c.connect(error));
    EXPECT_FALSE(c.request(Command::Create, 0));
    EXPECT_FALSE(c.connected());
    EXPECT_EQ(end(), ERROR_SUCCESS);
}

TEST_F(ScreenService, EndsWhenNobodyUsesIt) {
    options.idleStopMs = 400;
    start();
    ASSERT_EQ(server.wait_for(3s), std::future_status::ready);
    EXPECT_EQ(server.get(), ERROR_SUCCESS);
}

TEST_F(ScreenService, DoesNotEndUnderAClientAndStartsAgainForTheNext) {
    options.idleStopMs = 400;
    start();
    {
        ScreenClient c(client());
        ClientError error;
        ASSERT_TRUE(c.connect(error));
        ASSERT_TRUE(c.request(Command::Create, 0));
        EXPECT_EQ(server.wait_for(900ms), std::future_status::timeout);
    }
    ASSERT_EQ(server.wait_for(3s), std::future_status::ready);
    server.get();
    // The client asks for a start until the server is back.
    ClientOptions o = client();
    bool started = false;
    o.start = [this, &started] {
        if (!started) start();
        started = true;
    };
    ScreenClient next(o);
    ClientError error;
    EXPECT_TRUE(next.connect(error)) << toString(error);
    EXPECT_TRUE(started);
}

TEST_F(ScreenService, DropsAnOwnerThatHoldsNothing) {
    options.ownerIdleMs = 300;
    start();
    ScreenClient c(client());
    ClientError error;
    ASSERT_TRUE(c.connect(error));
    std::this_thread::sleep_for(800ms);
    EXPECT_FALSE(c.request(Command::Query));
    EXPECT_TRUE(c.connect(error));
}

TEST_F(ScreenService, OnlyOneServerPerName) {
    start();
    FakeFactory other;
    const HANDLE never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ServerOptions second = options;
    second.listening = nullptr;
    second.idleStopMs = 100;
    EXPECT_NE(runServer(second, other, never), ERROR_SUCCESS);
    CloseHandle(never);
}

TEST_F(ScreenService, APipeThatIsNotTheServicesIsNotTrusted) {
    start();
    ClientOptions o = client();
    o.trust = {}; // the real check: the server's process is the service's
    o.connectTimeoutMs = 200;
    ScreenClient c(o);
    ClientError error;
    EXPECT_FALSE(c.connect(error));
    EXPECT_EQ(error, ClientError::Untrusted);
    EXPECT_EQ(factory.creations, 0);
}
