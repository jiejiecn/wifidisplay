// SPDX-License-Identifier: GPL-3.0-only
#include "ed/host/screen_client.h"

#include <winsvc.h>

namespace ed::screens {
namespace {

void startScreenService() {
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return;
    if (const SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_START)) {
        StartServiceW(service, 0, nullptr); // fails while it runs or stops: the caller tries again
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
}

// The pipe's server is the process the service control manager runs as our service; a pipe of the same name
// made by anyone else is not believed.
bool servedByService(HANDLE pipe) {
    ULONG server = 0;
    if (!GetNamedPipeServerProcessId(pipe, &server) || server == 0) return false;
    bool same = false;
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    if (const SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_QUERY_STATUS)) {
        SERVICE_STATUS_PROCESS status{};
        DWORD size = 0;
        same = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status),
                                    sizeof(status), &size) &&
               status.dwProcessId == server;
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return same;
}

} // namespace

const char* toString(ClientError error) {
    switch (error) {
    case ClientError::None: return "ok";
    case ClientError::Unavailable: return "the screen service cannot be reached";
    case ClientError::InUse: return "another running instance owns the virtual screens";
    case ClientError::BadVersion: return "the screen service is of another version";
    case ClientError::Untrusted: return "the pipe is not served by the screen service";
    case ClientError::Disconnected: return "the screen service ended the connection";
    }
    return "?";
}

ScreenClient::ScreenClient(ClientOptions options) : options_(std::move(options)) {
    if (!options_.start) options_.start = startScreenService;
    if (!options_.trust) options_.trust = servedByService;
    event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

ScreenClient::~ScreenClient() {
    close();
    if (event_) CloseHandle(event_);
}

void ScreenClient::close() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
}

std::optional<Reply> ScreenClient::exchange(const Request& request, DWORD timeoutMs) {
    const Message out = encode(request);
    Message in{};
    auto finish = [&](BOOL started, OVERLAPPED& io, DWORD& bytes) {
        if (!started) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (WaitForSingleObject(io.hEvent, timeoutMs) != WAIT_OBJECT_0) CancelIoEx(pipe_, &io);
        }
        return GetOverlappedResult(pipe_, &io, &bytes, TRUE) != FALSE;
    };
    DWORD bytes = 0;
    OVERLAPPED write{};
    write.hEvent = event_;
    ResetEvent(event_);
    if (!finish(WriteFile(pipe_, out.data(), static_cast<DWORD>(out.size()), nullptr, &write), write, bytes)) {
        return std::nullopt;
    }
    OVERLAPPED read{};
    read.hEvent = event_;
    ResetEvent(event_);
    if (!finish(ReadFile(pipe_, in.data(), static_cast<DWORD>(in.size()), nullptr, &read), read, bytes)) {
        return std::nullopt;
    }
    return decodeReply(std::span<const std::uint8_t>(in.data(), bytes));
}

bool ScreenClient::connect(ClientError& error) {
    error = ClientError::None;
    if (connected()) return true;
    error = ClientError::Unavailable;
    const ULONGLONG deadline = GetTickCount64() + options_.connectTimeoutMs;
    // The service may be starting, or just ending after its idle time: try until it answers.
    for (;;) {
        // SECURITY_IDENTIFICATION: whoever serves the pipe cannot act as this user.
        pipe_ = CreateFileW(options_.pipeName.c_str(), kPipeClientAccess, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (connected()) {
            if (!options_.trust(pipe_)) {
                error = ClientError::Untrusted;
            } else {
                DWORD mode = PIPE_READMODE_MESSAGE;
                const auto reply = SetNamedPipeHandleState(pipe_, &mode, nullptr, nullptr)
                                       ? exchange({Command::Query}, 3000)
                                       : std::nullopt;
                if (reply && reply->status == Status::Ok) {
                    error = ClientError::None;
                    return true;
                }
                if (reply && reply->status != Status::Failed) {
                    error = reply->status == Status::InUse ? ClientError::InUse : ClientError::BadVersion;
                    close();
                    return false;
                }
                error = ClientError::Unavailable;
            }
            close();
        } else if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(options_.pipeName.c_str(), 200);
        } else {
            options_.start();
        }
        if (GetTickCount64() >= deadline) return false;
        Sleep(50);
    }
}

std::optional<Reply> ScreenClient::request(Command command, std::uint32_t slot) {
    if (!connected()) return std::nullopt;
    auto reply = exchange({command, slot}, options_.requestTimeoutMs);
    if (!reply) close();
    return reply;
}

} // namespace ed::screens
