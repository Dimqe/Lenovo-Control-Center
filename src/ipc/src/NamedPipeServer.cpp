#include "lcc/ipc/NamedPipeServer.hpp"

#include "lcc/ipc/IpcFraming.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/PipeDacl.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <span>
#include <string>

namespace lcc::ipc {

namespace {

struct UniqueEventHandle {
    HANDLE handle{nullptr};

    UniqueEventHandle() = default;
    explicit UniqueEventHandle(HANDLE h) noexcept : handle(h) {}
    ~UniqueEventHandle() {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
    UniqueEventHandle(const UniqueEventHandle&) = delete;
    UniqueEventHandle& operator=(const UniqueEventHandle&) = delete;
};

Result<std::wstring> utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return Result<std::wstring>::ok(std::wstring{});
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        nullptr, 0);
    if (needed <= 0) {
        return Result<std::wstring>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid UTF-8 pipe name",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.utf8_to_wide",
        });
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS,
            utf8.data(), static_cast<int>(utf8.size()),
            out.data(), needed) != needed) {
        return Result<std::wstring>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to convert pipe name to UTF-16",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.utf8_to_wide_write",
        });
    }
    return Result<std::wstring>::ok(std::move(out));
}

DWORD clampTimeoutMs(std::chrono::milliseconds timeout) noexcept {
    if (timeout.count() <= 0) {
        return 0u;
    }
    constexpr int64_t kMaxWaitMs = 0x7FFFFFFE;
    return static_cast<DWORD>(timeout.count() > kMaxWaitMs ? kMaxWaitMs : timeout.count());
}

/// Waits on an in-flight OVERLAPPED operation with bounded timeout and cancellation event.
/// On timeout or cancellation, unconditionally calls CancelIoEx and drains via
/// GetOverlappedResult(..., TRUE) so the kernel NEVER accesses caller buffers/events after return.
Result<DWORD> waitAndDrainOverlapped(
    HANDLE pipeHandle,
    OVERLAPPED& ov,
    HANDLE ioEvent,
    HANDLE cancelEvent,
    DWORD timeoutMs,
    const char* context) {
    HANDLE waitHandles[2] = {ioEvent, cancelEvent};
    const DWORD count = (cancelEvent != nullptr) ? 2u : 1u;
    const DWORD waitRes = WaitForMultipleObjects(count, waitHandles, FALSE, timeoutMs);

    if (waitRes == WAIT_OBJECT_0) {
        DWORD transferred = 0;
        if (!GetOverlappedResult(pipeHandle, &ov, &transferred, FALSE)) {
            const DWORD err = GetLastError();
            return Result<DWORD>::err(Error{
                ErrorCode::IpcConnectionFailed,
                "Named Pipe overlapped I/O failed",
                static_cast<uint32_t>(err),
                context,
            });
        }
        return Result<DWORD>::ok(transferred);
    }

    // Timeout, cancellation, or wait error: cancel IRP and wait synchronously for kernel drain.
    (void)CancelIoEx(pipeHandle, &ov);
    DWORD drainedBytes = 0;
    (void)GetOverlappedResult(pipeHandle, &ov, &drainedBytes, TRUE);

    if (waitRes == WAIT_OBJECT_0 + 1) {
        return Result<DWORD>::err(Error{
            ErrorCode::Cancelled,
            "Named Pipe server operation cancelled",
            ERROR_OPERATION_ABORTED,
            context,
        });
    }
    if (waitRes == WAIT_TIMEOUT) {
        return Result<DWORD>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe server operation timed out",
            WAIT_TIMEOUT,
            context,
        });
    }
    return Result<DWORD>::err(Error{
        ErrorCode::SystemApiFailed,
        "WaitForMultipleObjects failed on Named Pipe overlapped I/O",
        static_cast<uint32_t>(GetLastError()),
        context,
    });
}

void scrubString(std::string& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

struct ScopedStringScrub {
    std::string& target;
    ~ScopedStringScrub() { scrubString(target); }
};

Result<size_t> overlappedReadChunk(
    HANDLE pipeHandle,
    HANDLE cancelEvent,
    std::span<uint8_t> dst,
    std::chrono::steady_clock::time_point deadline) {
    if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0) {
        return Result<size_t>::err(Error{
            ErrorCode::Cancelled,
            "Named Pipe server read cancelled",
            ERROR_OPERATION_ABORTED,
            "ipc.server.read_cancelled",
        });
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return Result<size_t>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe read timed out",
            WAIT_TIMEOUT,
            "ipc.server.read_deadline",
        });
    }
    const DWORD remainingMs = clampTimeoutMs(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now));

    UniqueEventHandle ioEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (ioEvent.handle == nullptr) {
        return Result<size_t>::err(Error{
            ErrorCode::SystemApiFailed,
            "CreateEventW failed for overlapped pipe read",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.read_event",
        });
    }

    OVERLAPPED ov{};
    ov.hEvent = ioEvent.handle;

    DWORD bytesRead = 0;
    const BOOL ok = ReadFile(
        pipeHandle,
        dst.data(),
        static_cast<DWORD>(dst.size()),
        &bytesRead,
        &ov);
    if (ok) {
        return Result<size_t>::ok(static_cast<size_t>(bytesRead));
    }

    const DWORD err = GetLastError();
    if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == ERROR_NO_DATA) {
        return Result<size_t>::ok(0u);
    }
    if (err != ERROR_IO_PENDING) {
        return Result<size_t>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Named Pipe ReadFile failed",
            static_cast<uint32_t>(err),
            "ipc.server.read_file",
        });
    }

    auto waitRes = waitAndDrainOverlapped(
        pipeHandle, ov, ioEvent.handle, cancelEvent, remainingMs, "ipc.server.read_wait");
    if (!waitRes.hasValue()) {
        if (waitRes.error().win32Error == ERROR_BROKEN_PIPE
            || waitRes.error().win32Error == ERROR_PIPE_NOT_CONNECTED
            || waitRes.error().win32Error == ERROR_NO_DATA) {
            return Result<size_t>::ok(0u);
        }
        return Result<size_t>::err(waitRes.error());
    }
    return Result<size_t>::ok(static_cast<size_t>(waitRes.value()));
}

Result<size_t> overlappedWriteChunk(
    HANDLE pipeHandle,
    HANDLE cancelEvent,
    std::span<const uint8_t> src,
    std::chrono::steady_clock::time_point deadline) {
    if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0) {
        return Result<size_t>::err(Error{
            ErrorCode::Cancelled,
            "Named Pipe server write cancelled",
            ERROR_OPERATION_ABORTED,
            "ipc.server.write_cancelled",
        });
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return Result<size_t>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe write timed out",
            WAIT_TIMEOUT,
            "ipc.server.write_deadline",
        });
    }
    const DWORD remainingMs = clampTimeoutMs(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now));

    UniqueEventHandle ioEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (ioEvent.handle == nullptr) {
        return Result<size_t>::err(Error{
            ErrorCode::SystemApiFailed,
            "CreateEventW failed for overlapped pipe write",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.write_event",
        });
    }

    OVERLAPPED ov{};
    ov.hEvent = ioEvent.handle;

    DWORD bytesWritten = 0;
    const BOOL ok = WriteFile(
        pipeHandle,
        src.data(),
        static_cast<DWORD>(src.size()),
        &bytesWritten,
        &ov);
    if (ok) {
        return Result<size_t>::ok(static_cast<size_t>(bytesWritten));
    }

    const DWORD err = GetLastError();
    if (err != ERROR_IO_PENDING) {
        return Result<size_t>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Named Pipe WriteFile failed",
            static_cast<uint32_t>(err),
            "ipc.server.write_file",
        });
    }

    auto waitRes = waitAndDrainOverlapped(
        pipeHandle, ov, ioEvent.handle, cancelEvent, remainingMs, "ipc.server.write_wait");
    if (!waitRes.hasValue()) {
        return Result<size_t>::err(waitRes.error());
    }
    return Result<size_t>::ok(static_cast<size_t>(waitRes.value()));
}

} // namespace

struct NamedPipeServer::Impl {
    NamedPipeServerConfig config;
    MutualSecurityVerifier verifier;
    IpcSessionState sessionState;

    mutable std::mutex ioMutex;
    HANDLE pipeHandle{INVALID_HANDLE_VALUE};
    UniqueEventHandle cancelEvent;
    std::string pipeName;

    std::atomic<ServerState> state{ServerState::Idle};
    std::atomic<bool> handshakeAckSent{false};
    std::atomic<bool> stopRequested{false};
    bool clientConnected{false};

    explicit Impl(NamedPipeServerConfig cfg)
        : config(std::move(cfg)),
          verifier(config.identityInspector),
          sessionState(config.maxNoncesPerSession),
          cancelEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    void closePipeLocked() noexcept {
        sessionState.invalidate();
        if (pipeHandle != INVALID_HANDLE_VALUE) {
            if (clientConnected) {
                // Never call FlushFileBuffers here: a stalled or adversarial peer could block
                // teardown/stop() indefinitely. DisconnectNamedPipe + CloseHandle tears down immediately.
                (void)DisconnectNamedPipe(pipeHandle);
                clientConnected = false;
            }
            CloseHandle(pipeHandle);
            pipeHandle = INVALID_HANDLE_VALUE;
        }
        state.store(ServerState::Closed, std::memory_order_release);
    }

    Result<std::string> readFrameWithDeadline(std::chrono::steady_clock::time_point deadline) {
        return readFrame([&](std::span<uint8_t> dst) {
            return overlappedReadChunk(pipeHandle, cancelEvent.handle, dst, deadline);
        });
    }

    Result<void> writeFrameWithDeadline(
        std::string_view payload,
        std::chrono::steady_clock::time_point deadline) {
        return writeFrame(
            [&](std::span<const uint8_t> src) {
                return overlappedWriteChunk(pipeHandle, cancelEvent.handle, src, deadline);
            },
            payload);
    }
};

NamedPipeServer::NamedPipeServer(NamedPipeServerConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

NamedPipeServer::~NamedPipeServer() {
    stop();
}

Result<void> NamedPipeServer::listen() {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);

    if (impl_->stopRequested.load(std::memory_order_acquire)
        || impl_->state.load(std::memory_order_acquire) != ServerState::Idle) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "NamedPipeServer cannot listen in current state",
            0,
            "ipc.server.invalid_state",
        });
    }

    if (impl_->cancelEvent.handle == nullptr) {
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to initialize server cancellation event",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.cancel_event",
        });
    }

    auto pipeNameRes = buildPipeName(impl_->config.sessionId, impl_->config.pipeId);
    if (!pipeNameRes.hasValue()) {
        return Result<void>::err(pipeNameRes.error());
    }

    auto pipeNameWRes = utf8ToWide(pipeNameRes.value());
    if (!pipeNameWRes.hasValue()) {
        return Result<void>::err(pipeNameWRes.error());
    }

    auto daclRes = impl_->config.allowedUserSid.empty()
        ? PipeDacl::createForCurrentUser()
        : PipeDacl::createForUserSid(impl_->config.allowedUserSid);
    if (!daclRes.hasValue()) {
        return Result<void>::err(daclRes.error());
    }

    auto* sa = static_cast<SECURITY_ATTRIBUTES*>(daclRes.value().nativeSecurityAttributes());
    if (sa == nullptr) {
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "Refusing to create Named Pipe without a valid protected DACL",
            0,
            "ipc.server.null_dacl",
        });
    }

    // Strict exclusive pipe creation: FILE_FLAG_FIRST_PIPE_INSTANCE, maxInstances=1,
    // PIPE_REJECT_REMOTE_CLIENTS, FILE_FLAG_OVERLAPPED, byte mode matching IpcFraming.
    HANDLE hPipe = CreateNamedPipeW(
        pipeNameWRes.value().c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        static_cast<DWORD>(kMaxFrameBytes),
        static_cast<DWORD>(kMaxFrameBytes),
        0,
        sa);
    if (hPipe == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            (err == ERROR_ACCESS_DENIED) ? ErrorCode::AccessDenied : ErrorCode::IpcConnectionFailed,
            "CreateNamedPipeW failed to create exclusive Named Pipe instance",
            static_cast<uint32_t>(err),
            "ipc.server.create_pipe",
        });
    }

    impl_->pipeHandle = hPipe;
    impl_->pipeName = std::move(pipeNameRes.value());
    impl_->handshakeAckSent.store(false, std::memory_order_release);
    impl_->state.store(ServerState::Listening, std::memory_order_release);
    return Result<void>::ok();
}

Result<ProcessIdentitySnapshot> NamedPipeServer::acceptAndAuthenticate(
    std::chrono::milliseconds connectTimeout,
    std::chrono::milliseconds handshakeTimeout) {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);

    if (impl_->state.load(std::memory_order_acquire) != ServerState::Listening
        || impl_->pipeHandle == INVALID_HANDLE_VALUE) {
        return Result<ProcessIdentitySnapshot>::err(Error{
            ErrorCode::InvalidArgument,
            "NamedPipeServer must be listening before accepting a connection",
            0,
            "ipc.server.not_listening",
        });
    }

    UniqueEventHandle connEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (connEvent.handle == nullptr) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(Error{
            ErrorCode::SystemApiFailed,
            "CreateEventW failed for ConnectNamedPipe",
            static_cast<uint32_t>(GetLastError()),
            "ipc.server.connect_event",
        });
    }

    OVERLAPPED ov{};
    ov.hEvent = connEvent.handle;

    const BOOL connected = ConnectNamedPipe(impl_->pipeHandle, &ov);
    if (!connected) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            auto waitRes = waitAndDrainOverlapped(
                impl_->pipeHandle,
                ov,
                connEvent.handle,
                impl_->cancelEvent.handle,
                clampTimeoutMs(connectTimeout),
                "ipc.server.connect_wait");
            if (!waitRes.hasValue()) {
                impl_->closePipeLocked();
                return Result<ProcessIdentitySnapshot>::err(waitRes.error());
            }
        } else if (err != ERROR_PIPE_CONNECTED) {
            impl_->closePipeLocked();
            return Result<ProcessIdentitySnapshot>::err(Error{
                ErrorCode::IpcConnectionFailed,
                "ConnectNamedPipe failed",
                static_cast<uint32_t>(err),
                "ipc.server.connect_pipe",
            });
        }
    }

    impl_->clientConnected = true;
    impl_->state.store(ServerState::ConnectedUnverified, std::memory_order_release);

    // Step 1: Retrieve client PID directly from the connected kernel pipe handle.
    ULONG rawClientPid = 0;
    if (!GetNamedPipeClientProcessId(impl_->pipeHandle, &rawClientPid) || rawClientPid == 0) {
        const DWORD err = GetLastError();
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "GetNamedPipeClientProcessId failed on connected pipe",
            static_cast<uint32_t>(err),
            "ipc.server.client_pid",
        });
    }

    // Step 2: Verify client process identity fail-closed BEFORE reading or acknowledging handshake.
    auto verifyRes = impl_->verifier.verifyPeer(
        static_cast<uint32_t>(rawClientPid),
        impl_->config.clientPolicy);
    if (!verifyRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(verifyRes.error());
    }

    // Step 3: Read and validate HandshakeHello within handshakeTimeout.
    const auto handshakeDeadline = std::chrono::steady_clock::now() + handshakeTimeout;
    auto helloFrameRes = impl_->readFrameWithDeadline(handshakeDeadline);
    if (!helloFrameRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(helloFrameRes.error());
    }

    auto helloRes = deserializeHandshakeHello(helloFrameRes.value());
    if (!helloRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "Invalid HandshakeHello from peer; terminating connection",
            0,
            "ipc.server.handshake_hello_invalid",
        });
    }

    // Step 4: Generate 128-bit cryptographic sessionToken (BCryptGenRandom) and send HandshakeAck.
    auto tokenRes = impl_->sessionState.beginHandshake();
    if (!tokenRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(tokenRes.error());
    }

    HandshakeAck ack;
    ack.protocolVersion = kProtocolVersion;
    ack.sessionToken = std::move(tokenRes.value());
    ack.idleTimeoutSeconds = impl_->config.idleTimeoutSeconds > 0 ? impl_->config.idleTimeoutSeconds : 60u;
    ScopedStringScrub scrubAckToken{ack.sessionToken};

    auto ackJsonRes = serializeHandshakeAck(ack);
    if (!ackJsonRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(ackJsonRes.error());
    }
    ScopedStringScrub scrubAckJson{ackJsonRes.value()};

    auto writeAckRes = impl_->writeFrameWithDeadline(ackJsonRes.value(), handshakeDeadline);
    if (!writeAckRes.hasValue()) {
        impl_->closePipeLocked();
        return Result<ProcessIdentitySnapshot>::err(writeAckRes.error());
    }

    impl_->handshakeAckSent.store(true, std::memory_order_release);
    impl_->state.store(ServerState::Authenticated, std::memory_order_release);
    return Result<ProcessIdentitySnapshot>::ok(std::move(verifyRes.value()));
}

Result<void> NamedPipeServer::serveOneRequest(
    const ServerCommandHandler& handler,
    std::chrono::milliseconds ioTimeout) {
    if (!handler) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Server command handler must not be null",
            0,
            "ipc.server.null_handler",
        });
    }

    const auto deadline = std::chrono::steady_clock::now() + ioTimeout;

    // Phase A (under ioMutex): read frame, authenticate session, validate allowlist.
    uint64_t requestId = 0;
    ValidatedCommand validatedCmd;
    std::optional<CommandResponse> earlyErrorResponse;

    {
        std::lock_guard<std::mutex> lock(impl_->ioMutex);
        if (impl_->state.load(std::memory_order_acquire) != ServerState::Authenticated
            || impl_->pipeHandle == INVALID_HANDLE_VALUE) {
            return Result<void>::err(Error{
                ErrorCode::IpcSecurityViolation,
                "Cannot serve request on an unauthenticated or closed server",
                0,
                "ipc.server.not_authenticated",
            });
        }

        auto frameRes = impl_->readFrameWithDeadline(deadline);
        if (!frameRes.hasValue()) {
            impl_->closePipeLocked();
            return Result<void>::err(frameRes.error());
        }
        ScopedStringScrub scrubRawFrame{frameRes.value()};

        auto reqRes = deserializeCommandRequest(frameRes.value());
        if (!reqRes.hasValue()) {
            impl_->closePipeLocked();
            return Result<void>::err(Error{
                ErrorCode::IpcSecurityViolation,
                "Malformed CommandRequest frame; closing channel",
                0,
                "ipc.server.bad_request_envelope",
            });
        }

        CommandRequest& req = reqRes.value();
        ScopedStringScrub scrubReqToken{req.sessionToken};
        requestId = req.requestId;

        // Enforce session token, monotonic requestId, unique nonce, and replay-cache cap.
        auto sessRes = impl_->sessionState.validateRequest(req.sessionToken, req.requestId, req.nonce);
        if (!sessRes.hasValue()) {
            impl_->closePipeLocked();
            return Result<void>::err(sessRes.error());
        }

        // Enforce strict 7-command allowlist and per-command parameter schema.
        auto allowRes = CommandAllowlistValidator::validate(req.command, req.paramsJson);
        if (!allowRes.hasValue()) {
            CommandResponse errResp;
            errResp.protocolVersion = kProtocolVersion;
            errResp.requestId = requestId;
            errResp.ok = false;
            errResp.errorCode = allowRes.error().code;
            errResp.errorMessage = allowRes.error().message;
            errResp.win32Error = allowRes.error().win32Error;
            earlyErrorResponse = std::move(errResp);
        } else {
            validatedCmd = std::move(allowRes.value());
        }
    }

    // Phase B (OUTSIDE ioMutex): invoke command handler so stop() never deadlocks with handler.
    CommandResponse response;
    if (earlyErrorResponse.has_value()) {
        response = std::move(*earlyErrorResponse);
    } else {
        auto execRes = handler(validatedCmd);
        response.protocolVersion = kProtocolVersion;
        response.requestId = requestId;
        if (execRes.hasValue()) {
            response.ok = true;
            response.errorCode = ErrorCode::None;
            response.resultJson = execRes.value().empty() ? std::string("{}") : std::move(execRes.value());
        } else {
            response.ok = false;
            response.errorCode = execRes.error().code;
            response.errorMessage = execRes.error().message;
            response.win32Error = execRes.error().win32Error;
            response.resultJson = "{}";
        }
    }

    // Phase C (under ioMutex): serialize and write response frame.
    {
        std::lock_guard<std::mutex> lock(impl_->ioMutex);
        if (impl_->state.load(std::memory_order_acquire) != ServerState::Authenticated
            || impl_->pipeHandle == INVALID_HANDLE_VALUE) {
            return Result<void>::err(Error{
                ErrorCode::Cancelled,
                "Server closed before response could be written",
                0,
                "ipc.server.closed_before_reply",
            });
        }

        auto respJsonRes = serializeCommandResponse(response);
        if (!respJsonRes.hasValue()) {
            impl_->closePipeLocked();
            return Result<void>::err(respJsonRes.error());
        }

        auto writeRes = impl_->writeFrameWithDeadline(respJsonRes.value(), deadline);
        if (!writeRes.hasValue()) {
            impl_->closePipeLocked();
            return Result<void>::err(writeRes.error());
        }
    }

    return Result<void>::ok();
}

Result<void> NamedPipeServer::runSessionLoop(
    const ServerCommandHandler& handler,
    std::chrono::milliseconds idleTimeout) {
    while (!impl_->stopRequested.load(std::memory_order_acquire)
           && impl_->state.load(std::memory_order_acquire) == ServerState::Authenticated) {
        auto stepRes = serveOneRequest(handler, idleTimeout);
        if (!stepRes.hasValue()) {
            return stepRes;
        }
    }
    return Result<void>::ok();
}

void NamedPipeServer::stop() {
    impl_->stopRequested.store(true, std::memory_order_release);
    if (impl_->cancelEvent.handle != nullptr) {
        (void)SetEvent(impl_->cancelEvent.handle);
    }
    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    impl_->closePipeLocked();
}

ServerState NamedPipeServer::state() const noexcept {
    return impl_->state.load(std::memory_order_acquire);
}

std::string NamedPipeServer::pipeName() const {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    return impl_->pipeName;
}

bool NamedPipeServer::isHandshakeAckSent() const noexcept {
    return impl_->handshakeAckSent.load(std::memory_order_acquire);
}

SessionLifecycle NamedPipeServer::sessionLifecycle() const {
    return impl_->sessionState.lifecycle();
}

} // namespace lcc::ipc
