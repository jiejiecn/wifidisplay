// SPDX-License-Identifier: GPL-3.0-only
// wifidisplay-mdns-probe: developer tool for automatic discovery (docs/03-protocol.md section 1).
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>

#include "ed/net/clock.h"
#include "ed/net/mdns.h"

namespace {

using namespace ed;

int usage() {
    std::fputs(
        "wifidisplay-mdns-probe browse [seconds]\n"
        "wifidisplay-mdns-probe announce <name> <port> [seconds] [--id <uuid>] [--busy-after <seconds>]\n",
        stderr);
    return 2;
}

std::string utf8(const wchar_t* text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
    out.pop_back();
    return out;
}

std::string randomId() {
    std::random_device random;
    char text[37];
    std::snprintf(text, sizeof text, "%08x-%04x-4%03x-a%03x-%04x%08x", random(), random() & 0xFFFF,
                  random() & 0xFFF, random() & 0xFFF, random() & 0xFFFF, random());
    return text;
}

int browse(int seconds) {
    const std::uint64_t start = net::nowUs();
    const auto elapsed = [start] { return static_cast<double>(net::nowUs() - start) / 1e6; };
    net::MdnsBrowser browser;
    browser.start([&](const std::vector<net::DiscoveredDevice>& devices) {
        std::printf("[%7.3f s] %zu device(s)\n", elapsed(), devices.size());
        for (const auto& d : devices)
            std::printf("    %s  \"%s\"  id=%s name=\"%s\"\n      ver=%s proto=%d state=%s fp=%s auto=%d\n",
                        d.endpoint.toString().c_str(), d.info.instance.c_str(), d.info.id.c_str(),
                        d.info.name.c_str(), d.info.version.c_str(), d.info.protocol,
                        discovery::toString(d.info.state), d.info.fingerprint.c_str(),
                        d.info.autoConnect ? 1 : 0);
        std::fflush(stdout);
    });
    browser.setActive(true);
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    if (!browser.lastError().empty()) std::printf("error: %s\n", browser.lastError().c_str());
    browser.stop();
    return 0;
}

int announce(const discovery::ServiceInfo& info, int seconds, int busyAfter) {
    net::MdnsResponder responder;
    responder.start(info);
    std::string shown, problem;
    bool busy = false;
    for (int i = 0; i < seconds * 10; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (responder.announced() && responder.instanceName() != shown) {
            shown = responder.instanceName();
            std::printf("announced \"%s\" port %u id %s\n", shown.c_str(), info.port,
                        info.id.c_str());
        }
        if (responder.lastError() != problem) {
            problem = responder.lastError();
            std::printf("error: %s\n", problem.empty() ? "(cleared)" : problem.c_str());
        }
        if (!busy && busyAfter >= 0 && i >= busyAfter * 10) {
            busy = true;
            discovery::ServiceInfo changed = info;
            changed.state = discovery::DeviceState::Busy;
            responder.update(changed);
            std::puts("state=busy");
        }
        std::fflush(stdout);
    }
    responder.stop();
    std::puts("stopped");
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) return usage();
    const std::wstring_view command = argv[1];
    if (command == L"browse") return browse(argc > 2 ? _wtoi(argv[2]) : 10);
    if (command != L"announce" || argc < 4) return usage();

    discovery::ServiceInfo info;
    info.name = utf8(argv[2]);
    info.port = static_cast<std::uint16_t>(_wtoi(argv[3]));
    info.version = "probe";
    info.protocol = 2;
    info.state = discovery::DeviceState::Pairing;
    info.fingerprint = "0011223344556677";
    info.autoConnect = true;
    int seconds = 30, busyAfter = -1;
    for (int i = 4; i < argc; ++i) {
        const std::wstring_view a = argv[i];
        if (a == L"--id" && i + 1 < argc)
            info.id = utf8(argv[++i]);
        else if (a == L"--busy-after" && i + 1 < argc)
            busyAfter = _wtoi(argv[++i]);
        else
            seconds = _wtoi(argv[i]);
    }
    if (info.id.empty()) info.id = randomId();
    if (info.port == 0) return usage();
    return announce(info, seconds, busyAfter);
}
