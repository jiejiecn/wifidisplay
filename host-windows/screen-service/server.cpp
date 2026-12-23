// SPDX-License-Identifier: GPL-3.0-only
// One thread, overlapped I/O, no blocking call that a client controls. A connection becomes the owner with
// its first valid request while there is none; anyone else is told "in use".
#include "ed/host/screen_server.h"

#include <sddl.h>

#include <algorithm>
#include <array>

namespace ed::screens {
namespace {

constexpr std::size_t kConnections = 4;

struct Connection {
    enum class State { Listening, Reading };
    HANDLE pipe = INVALID_HANDLE_VALUE;
    OVERLAPPED io{};
    State state = State::Listening;
    bool pending = false;  // an overlapped operation may still use `io` and `buffer`
    bool refused = false;  // was answered with a refusal: only waits for the end
    ULONGLONG deadline = 0; // 0: none
    Message buffer{};
};

class Server {
public:
    Server(const ServerOptions& options, ScreenDeviceFactory& factory, HANDLE stop)
        : options_(options), factory_(factory), stop_(stop) {}

    ~Server() {
        for (auto& device : devices_) device.reset();
        for (Connection& c : connections_) {
            cancel(c);
            if (c.pipe != INVALID_HANDLE_VALUE) CloseHandle(c.pipe);
            if (c.io.hEvent) CloseHandle(c.io.hEvent);
        }
        if (writeEvent_) CloseHandle(writeEvent_);
        LocalFree(descriptor_);
    }

    DWORD run() {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(options_.sddl.c_str(), SDDL_REVISION_1,
                                                                  &descriptor_, nullptr)) {
            return GetLastError();
        }
        if (!writeEvent_) return ERROR_NOT_ENOUGH_MEMORY;
        for (std::size_t i = 0; i < kConnections; ++i) {
            Connection& c = connections_[i];
            c.io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!c.io.hEvent) return GetLastError();
            SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor_, FALSE};
            const DWORD first = i == 0 ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0;
            c.pipe = CreateNamedPipeW(options_.pipeName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | first,
                                      PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT |
                                          PIPE_REJECT_REMOTE_CLIENTS,
                                      kConnections, 256, 256, 0, &attributes);
            if (c.pipe == INVALID_HANDLE_VALUE) return GetLastError();
        }
        for (Connection& c : connections_) {
            if (const DWORD error = listen(c)) return error;
        }
        if (options_.listening) options_.listening();
        ownerlessSince_ = GetTickCount64();
        return loop();
    }

private:
    DWORD loop() {
        std::size_t turn = 0;
        for (;;) {
            const ULONGLONG now = GetTickCount64();
            if (!owner_ && now - ownerlessSince_ >= options_.idleStopMs) return ERROR_SUCCESS;
            ULONGLONG next = owner_ ? ~0ull : ownerlessSince_ + options_.idleStopMs;
            for (Connection& c : connections_) {
                if (!c.deadline) continue;
                if (now >= c.deadline) {
                    if (const DWORD error = reset(c)) return error;
                } else {
                    next = std::min(next, c.deadline);
                }
            }
            // The stop event first; the connections in turn, so that a busy one cannot starve the others.
            std::array<HANDLE, kConnections + 1> events{stop_};
            for (std::size_t i = 0; i < kConnections; ++i) {
                events[i + 1] = connections_[(turn + i) % kConnections].io.hEvent;
            }
            const DWORD wait = next == ~0ull ? INFINITE : static_cast<DWORD>(next > now ? next - now : 0);
            const DWORD signalled =
                WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, wait);
            if (signalled == WAIT_OBJECT_0) return ERROR_SUCCESS;
            if (signalled == WAIT_TIMEOUT) continue;
            if (signalled > WAIT_OBJECT_0 + kConnections) return GetLastError();
            const std::size_t index = (turn + signalled - WAIT_OBJECT_0 - 1) % kConnections;
            turn = (index + 1) % kConnections;
            if (const DWORD error = completed(connections_[index])) return error;
        }
    }

    void cancel(Connection& c) {
        if (!c.pending) return;
        CancelIoEx(c.pipe, &c.io);
        DWORD bytes = 0;
        GetOverlappedResult(c.pipe, &c.io, &bytes, TRUE);
        c.pending = false;
    }

    DWORD listen(Connection& c) {
        c.state = Connection::State::Listening;
        c.deadline = 0;
        c.refused = false;
        prepare(c);
        if (ConnectNamedPipe(c.pipe, &c.io)) return ERROR_SUCCESS; // the event is signalled
        switch (const DWORD error = GetLastError()) {
        case ERROR_IO_PENDING: c.pending = true; return ERROR_SUCCESS;
        case ERROR_PIPE_CONNECTED:
        case ERROR_NO_DATA: // came and went already: the read will fail and reset
            SetEvent(c.io.hEvent);
            return ERROR_SUCCESS;
        default: return error;
        }
    }

    // Nothing of the previous operation may be left in the OVERLAPPED.
    static void prepare(Connection& c) {
        const HANDLE event = c.io.hEvent;
        c.io = {};
        c.io.hEvent = event;
        ResetEvent(event);
    }

    // Ends the connection; the screens go with the owner's.
    DWORD reset(Connection& c) {
        cancel(c);
        if (owner_ == &c) {
            for (auto& device : devices_) device.reset();
            owner_ = nullptr;
            ownerlessSince_ = GetTickCount64();
        }
        DisconnectNamedPipe(c.pipe);
        return listen(c);
    }

    DWORD read(Connection& c) {
        prepare(c);
        if (!ReadFile(c.pipe, c.buffer.data(), static_cast<DWORD>(c.buffer.size()), nullptr, &c.io) &&
            GetLastError() != ERROR_IO_PENDING) {
            return reset(c); // gone, or a message that is too long
        }
        c.pending = true;
        return ERROR_SUCCESS;
    }

    // False: the reply could not be written at once, so the client is not reading.
    bool write(Connection& c, const Reply& reply) {
        const Message message = encode(reply);
        OVERLAPPED io{};
        io.hEvent = writeEvent_;
        DWORD written = 0;
        if (!WriteFile(c.pipe, message.data(), static_cast<DWORD>(message.size()), nullptr, &io)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (!GetOverlappedResult(c.pipe, &io, &written, FALSE)) CancelIoEx(c.pipe, &io);
        }
        return GetOverlappedResult(c.pipe, &io, &written, TRUE) && written == message.size();
    }

    DWORD completed(Connection& c) {
        DWORD bytes = 0;
        const BOOL ok = GetOverlappedResult(c.pipe, &c.io, &bytes, FALSE);
        const DWORD failure = ok ? ERROR_SUCCESS : GetLastError();
        if (failure == ERROR_IO_INCOMPLETE) return ERROR_SUCCESS;
        c.pending = false;
        if (c.state == Connection::State::Listening) {
            if (!ok && failure != ERROR_PIPE_CONNECTED) return reset(c);
            c.state = Connection::State::Reading;
            c.deadline = GetTickCount64() + options_.firstRequestMs;
            return read(c);
        }
        // Anything that is not exactly one request ends the connection.
        if (!ok || c.refused) return reset(c);
        const auto request = decodeRequest(std::span<const std::uint8_t>(c.buffer.data(), bytes));
        if (!request) return reset(c);

        Reply reply;
        if (request->version != kProtocolVersion) {
            reply.status = Status::BadVersion;
        } else if (owner_ && owner_ != &c) {
            reply.status = Status::InUse;
        } else {
            owner_ = &c;
            apply(*request, reply);
            if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) return ERROR_SUCCESS; // loop() ends next
        }
        for (std::uint32_t slot = 0; slot < kSlotCount; ++slot) {
            if (devices_[slot] && owner_ == &c) reply.slots |= 1u << slot;
        }
        if (!write(c, reply)) return reset(c);
        if (reply.status == Status::InUse || reply.status == Status::BadVersion) {
            c.refused = true;
            c.deadline = GetTickCount64() + options_.lingerMs;
        } else {
            c.deadline = reply.slots ? 0 : GetTickCount64() + options_.ownerIdleMs;
        }
        return read(c);
    }

    void apply(const Request& request, Reply& reply) {
        if (request.command == Command::Remove) {
            devices_[request.slot].reset();
        } else if (request.command == Command::Create && !devices_[request.slot]) {
            std::uint32_t error = 0;
            devices_[request.slot] = factory_.create(request.slot, stop_, error);
            if (!devices_[request.slot]) {
                reply.status = Status::Failed;
                reply.detail = error;
            }
        }
    }

    const ServerOptions& options_;
    ScreenDeviceFactory& factory_;
    const HANDLE stop_;
    const HANDLE writeEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    std::array<Connection, kConnections> connections_;
    std::array<std::unique_ptr<ScreenDevice>, kSlotCount> devices_;
    Connection* owner_ = nullptr;
    ULONGLONG ownerlessSince_ = 0;
};

} // namespace

DWORD runServer(const ServerOptions& options, ScreenDeviceFactory& factory, HANDLE stop) {
    Server server(options, factory, stop);
    return server.run();
}

} // namespace ed::screens
