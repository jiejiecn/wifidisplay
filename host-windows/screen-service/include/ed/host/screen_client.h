// SPDX-License-Identifier: GPL-3.0-only
// Client of the service. Starts it on demand, needs no elevation. The screens live as long as the connection.
#pragma once

#include <windows.h>

#include <functional>
#include <optional>
#include <string>

#include "ed/host/screen_protocol.h"

namespace ed::screens {

struct ClientOptions {
    std::wstring pipeName = kPipeName;
    // Makes a server appear; default: StartService(ExtendedDisplayScreens).
    std::function<void()> start;
    // Is the process behind `pipe` the server to trust? Default: it is the process of the service.
    std::function<bool(HANDLE pipe)> trust;
    DWORD connectTimeoutMs = 10'000;
    DWORD requestTimeoutMs = 15'000;
};

enum class ClientError { None, Unavailable, InUse, BadVersion, Untrusted, Disconnected };

const char* toString(ClientError error);

// Used by one thread at a time.
class ScreenClient {
public:
    explicit ScreenClient(ClientOptions options = {});
    ~ScreenClient(); // close()
    ScreenClient(const ScreenClient&) = delete;
    ScreenClient& operator=(const ScreenClient&) = delete;

    bool connected() const { return pipe_ != INVALID_HANDLE_VALUE; }
    // Connects (starting the service when needed) and becomes the owner. True when already connected.
    bool connect(ClientError& error);
    // Empty: the connection is gone (and closed); the service has removed the screens.
    std::optional<Reply> request(Command command, std::uint32_t slot = 0);
    void close(); // removes every screen

private:
    std::optional<Reply> exchange(const Request& request, DWORD timeoutMs);

    ClientOptions options_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
};

} // namespace ed::screens
