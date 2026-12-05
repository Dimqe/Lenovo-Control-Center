#include "lcc/ipc/NamedPipeClient.hpp"

#include "lcc/ipc/IpcFraming.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/IpcSessionState.hpp"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <span>
#include <string>

namespace lcc::ipc {

namespace {

using json = nlohmann::json;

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

bool isLowerHexString(std::string_view s) noexcept {
    for (char c : s) {
        const bool isDigit = (c >= '0' && c <= '9');
        const bool isHex = (c >= 'a' && c <= 'f');
        if (!isDigit && !isHex) {
            return false;
        }
    }
    return !s.empty();
}

std::string encodeLowerHex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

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
            "ipc.client.utf8_to_wide",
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
            "ipc.client.utf8_to_wide_write",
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
                "Named Pipe client overlapped I/O failed",
                static_cast<uint32_t>(err),
                context,
            });
        }
        return Result<DWORD>::ok(transferred);
    }

    (void)CancelIoEx(pipeHandle, &ov);
    DWORD drainedBytes = 0;
    (void)GetOverlappedResult(pipeHandle, &ov, &drainedBytes, TRUE);

    if (waitRes == WAIT_OBJECT_0 + 1) {
        return Result<DWORD>::err(Error{
            ErrorCode::Cancelled,
            "Named Pipe client operation cancelled",
            ERROR_OPERATION_ABORTED,
            context,
        });
    }
    if (waitRes == WAIT_TIMEOUT) {
        return Result<DWORD>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe client operation timed out",
            WAIT_TIMEOUT,
            context,
        });
    }
    return Result<DWORD>::err(Error{
        ErrorCode::SystemApiFailed,
        "WaitForMultipleObjects failed on Named Pipe client overlapped I/O",
        static_cast<uint32_t>(GetLastError()),
        context,
    });
}

Result<size_t> overlappedReadChunk(
    HANDLE pipeHandle,
    HANDLE cancelEvent,
    std::span<uint8_t> dst,
    std::chrono::steady_clock::time_point deadline) {
    if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0) {
        return Result<size_t>::err(Error{
            ErrorCode::Cancelled,
            "Named Pipe client read cancelled",
            ERROR_OPERATION_ABORTED,
            "ipc.client.read_cancelled",
        });
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return Result<size_t>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe client read timed out",
            WAIT_TIMEOUT,
            "ipc.client.read_deadline",
        });
    }
    const DWORD remainingMs = clampTimeoutMs(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now));

    UniqueEventHandle ioEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (ioEvent.handle == nullptr) {
        return Result<size_t>::err(Error{
            ErrorCode::SystemApiFailed,
            "CreateEventW failed for client read",
            static_cast<uint32_t>(GetLastError()),
            "ipc.client.read_event",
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
            "Named Pipe client ReadFile failed",
            static_cast<uint32_t>(err),
            "ipc.client.read_file",
        });
    }

    auto waitRes = waitAndDrainOverlapped(
        pipeHandle, ov, ioEvent.handle, cancelEvent, remainingMs, "ipc.client.read_wait");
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
            "Named Pipe client write cancelled",
            ERROR_OPERATION_ABORTED,
            "ipc.client.write_cancelled",
        });
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return Result<size_t>::err(Error{
            ErrorCode::Timeout,
            "Named Pipe client write timed out",
            WAIT_TIMEOUT,
            "ipc.client.write_deadline",
        });
    }
    const DWORD remainingMs = clampTimeoutMs(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now));

    UniqueEventHandle ioEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (ioEvent.handle == nullptr) {
        return Result<size_t>::err(Error{
            ErrorCode::SystemApiFailed,
            "CreateEventW failed for client write",
            static_cast<uint32_t>(GetLastError()),
            "ipc.client.write_event",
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
            "Named Pipe client WriteFile failed",
            static_cast<uint32_t>(err),
            "ipc.client.write_file",
        });
    }

    auto waitRes = waitAndDrainOverlapped(
        pipeHandle, ov, ioEvent.handle, cancelEvent, remainingMs, "ipc.client.write_wait");
    if (!waitRes.hasValue()) {
        return Result<size_t>::err(waitRes.error());
    }
    return Result<size_t>::ok(static_cast<size_t>(waitRes.value()));
}

Result<std::string> generateRequestNonce() {
    std::array<uint8_t, 16> raw{};
    auto rngRes = IpcSessionState::systemRandomBytes(raw);
    if (!rngRes.hasValue()) {
        SecureZeroMemory(raw.data(), raw.size());
        return Result<std::string>::err(rngRes.error());
    }
    std::string hex = encodeLowerHex(raw);
    SecureZeroMemory(raw.data(), raw.size());
    return Result<std::string>::ok(std::move(hex));
}

} // namespace

struct NamedPipeClient::Impl {
    NamedPipeClientConfig config;
    MutualSecurityVerifier verifier;

    mutable std::mutex ioMutex;
    HANDLE pipeHandle{INVALID_HANDLE_VALUE};
    UniqueEventHandle cancelEvent;
    std::string sessionToken;
    std::atomic<uint64_t> lastRequestId{0};
    std::atomic<ClientState> state{ClientState::Disconnected};
    std::atomic<bool> closeRequested{false};

    explicit Impl(NamedPipeClientConfig cfg)
        : config(std::move(cfg)),
          verifier(config.identityInspector),
          cancelEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    void closeLocked() noexcept {
        scrubString(sessionToken);
        if (pipeHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(pipeHandle);
            pipeHandle = INVALID_HANDLE_VALUE;
        }
        state.store(ClientState::Closed, std::memory_order_release);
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

NamedPipeClient::NamedPipeClient(NamedPipeClientConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

NamedPipeClient::~NamedPipeClient() {
    close();
}

Result<void> NamedPipeClient::connect(std::chrono::milliseconds timeout) {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);

    if (impl_->cancelEvent.handle == nullptr) {
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to initialize client cancellation event",
            static_cast<uint32_t>(GetLastError()),
            "ipc.client.cancel_event",
        });
    }

    const ClientState cur = impl_->state.load(std::memory_order_acquire);
    if (cur == ClientState::Authenticated) {
        return Result<void>::ok();
    }

    // Allow reconnect after a prior clean close() by resetting cancellation state.
    impl_->closeRequested.store(false, std::memory_order_release);
    (void)ResetEvent(impl_->cancelEvent.handle);
    scrubString(impl_->sessionToken);
    impl_->lastRequestId.store(0u, std::memory_order_release);

    auto pipeNameRes = buildPipeName(impl_->config.sessionId, impl_->config.pipeId);
    if (!pipeNameRes.hasValue()) {
        return Result<void>::err(pipeNameRes.error());
    }
    auto pipeNameWRes = utf8ToWide(pipeNameRes.value());
    if (!pipeNameWRes.hasValue()) {
        return Result<void>::err(pipeNameWRes.error());
    }

    impl_->state.store(ClientState::Connecting, std::memory_order_release);
    const auto deadline = std::chrono::steady_clock::now() + timeout;

    // Least-privilege client access matching PipeDacl::kUserPipeAccessMask (no FILE_CREATE_PIPE_INSTANCE).
    constexpr DWORD kClientAccessMask =
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE;
    constexpr DWORD kClientFlags =
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;

    HANDLE hPipe = INVALID_HANDLE_VALUE;
    while (true) {
        if (impl_->closeRequested.load(std::memory_order_acquire)) {
            impl_->closeLocked();
            return Result<void>::err(Error{
                ErrorCode::Cancelled,
                "Named Pipe client connect cancelled",
                ERROR_OPERATION_ABORTED,
                "ipc.client.connect_cancelled",
            });
        }

        hPipe = CreateFileW(
            pipeNameWRes.value().c_str(),
            kClientAccessMask,
            0,
            nullptr,
            OPEN_EXISTING,
            kClientFlags,
            nullptr);
        if (hPipe != INVALID_HANDLE_VALUE) {
            break;
        }

        const DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            impl_->closeLocked();
            return Result<void>::err(Error{
                ErrorCode::AccessDenied,
                "Access denied opening Named Pipe",
                static_cast<uint32_t>(err),
                "ipc.client.access_denied",
            });
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            impl_->closeLocked();
            return Result<void>::err(Error{
                ErrorCode::Timeout,
                "Timed out connecting to Named Pipe server",
                static_cast<uint32_t>(err),
                "ipc.client.connect_timeout",
            });
        }

        if (err == ERROR_PIPE_BUSY || err == ERROR_FILE_NOT_FOUND) {
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
            const DWORD sliceMs = static_cast<DWORD>(rem.count() > 25 ? 25 : (rem.count() > 0 ? rem.count() : 1));
            const DWORD w = WaitForSingleObject(impl_->cancelEvent.handle, sliceMs);
            if (w == WAIT_OBJECT_0) {
                impl_->closeLocked();
                return Result<void>::err(Error{
                    ErrorCode::Cancelled,
                    "Named Pipe client connect cancelled while waiting for server",
                    ERROR_OPERATION_ABORTED,
                    "ipc.client.connect_wait_cancelled",
                });
            }
            continue;
        }

        impl_->closeLocked();
        return Result<void>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Failed to open Named Pipe",
            static_cast<uint32_t>(err),
            "ipc.client.create_file",
        });
    }

    impl_->pipeHandle = hPipe;

    // Step 1: Retrieve server PID directly from the connected kernel pipe handle.
    ULONG rawServerPid = 0;
    if (!GetNamedPipeServerProcessId(impl_->pipeHandle, &rawServerPid) || rawServerPid == 0) {
        const DWORD err = GetLastError();
        impl_->closeLocked();
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "GetNamedPipeServerProcessId failed on connected pipe",
            static_cast<uint32_t>(err),
            "ipc.client.server_pid",
        });
    }

    // Step 2: Verify server identity fail-closed BEFORE sending HandshakeHello or trusting server.
    auto verifyRes = impl_->verifier.verifyPeer(
        static_cast<uint32_t>(rawServerPid),
        impl_->config.serverPolicy);
    if (!verifyRes.hasValue()) {
        impl_->closeLocked();
        return Result<void>::err(verifyRes.error());
    }

    // Step 3: Send HandshakeHello and receive HandshakeAck with 128-bit sessionToken.
    HandshakeHello hello;
    hello.protocolVersion = kProtocolVersion;
    hello.clientName = impl_->config.clientName.empty() ? std::string("legion-ui") : impl_->config.clientName;

    auto helloJsonRes = serializeHandshakeHello(hello);
    if (!helloJsonRes.hasValue()) {
        impl_->closeLocked();
        return Result<void>::err(helloJsonRes.error());
    }

    if (auto writeRes = impl_->writeFrameWithDeadline(helloJsonRes.value(), deadline); !writeRes.hasValue()) {
        impl_->closeLocked();
        return Result<void>::err(writeRes.error());
    }

    auto ackFrameRes = impl_->readFrameWithDeadline(deadline);
    if (!ackFrameRes.hasValue()) {
        impl_->closeLocked();
        return Result<void>::err(ackFrameRes.error());
    }
    ScopedStringScrub scrubAckFrame{ackFrameRes.value()};

    auto ackRes = deserializeHandshakeAck(ackFrameRes.value());
    if (!ackRes.hasValue()
        || ackRes.value().sessionToken.size() != IpcSessionState::kSessionTokenHexLength
        || !isLowerHexString(ackRes.value().sessionToken)) {
        impl_->closeLocked();
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "Invalid or malformed HandshakeAck from Named Pipe server",
            0,
            "ipc.client.handshake_ack_invalid",
        });
    }

    impl_->sessionToken = std::move(ackRes.value().sessionToken);
    impl_->lastRequestId.store(0u, std::memory_order_release);
    impl_->state.store(ClientState::Authenticated, std::memory_order_release);
    return Result<void>::ok();
}

Result<std::string> NamedPipeClient::sendRequest(
    std::string_view jsonPayload,
    std::chrono::milliseconds timeout) {
    // Strictly serialize sendRequest calls to guarantee monotonic requestId ordering on the wire.
    std::lock_guard<std::mutex> lock(impl_->ioMutex);

    if (impl_->closeRequested.load(std::memory_order_acquire)
        || impl_->state.load(std::memory_order_acquire) != ClientState::Authenticated
        || impl_->pipeHandle == INVALID_HANDLE_VALUE
        || impl_->sessionToken.empty()) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Named Pipe client is not authenticated and connected",
            0,
            "ipc.client.not_connected",
        });
    }

    if (jsonPayload.empty() || jsonPayload.size() > kMaxFrameBytes) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC request payload exceeds 256 KB limit or is empty",
            0,
            "ipc.client.payload_bounds",
        });
    }

    const json callerObj = json::parse(jsonPayload.begin(), jsonPayload.end(), nullptr, false);
    if (callerObj.is_discarded() || !callerObj.is_object()
        || !callerObj.contains("command") || !callerObj["command"].is_string()
        || !callerObj.contains("params") || !callerObj["params"].is_object()) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "IPC sendRequest payload must be a JSON object with string 'command' and object 'params'",
            0,
            "ipc.client.caller_payload",
        });
    }

    auto nonceRes = generateRequestNonce();
    if (!nonceRes.hasValue()) {
        impl_->closeLocked();
        return Result<std::string>::err(nonceRes.error());
    }

    const uint64_t prevId = impl_->lastRequestId.load(std::memory_order_acquire);
    if (prevId == UINT64_MAX) {
        impl_->closeLocked();
        return Result<std::string>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC requestId counter exhausted; closing session",
            0,
            "ipc.client.request_id_overflow",
        });
    }
    const uint64_t nextId = prevId + 1u;

    CommandRequest req;
    req.protocolVersion = kProtocolVersion;
    req.sessionToken = impl_->sessionToken;
    req.requestId = nextId;
    req.nonce = std::move(nonceRes.value());
    req.command = callerObj["command"].get<std::string>();
    req.paramsJson = callerObj["params"].dump(-1, ' ', false, json::error_handler_t::replace);
    ScopedStringScrub scrubReqToken{req.sessionToken};

    auto reqJsonRes = serializeCommandRequest(req);
    if (!reqJsonRes.hasValue()) {
        return Result<std::string>::err(reqJsonRes.error());
    }
    ScopedStringScrub scrubReqJson{reqJsonRes.value()};

    // Advance monotonic counter before transmission so a failed write never reuses a requestId.
    impl_->lastRequestId.store(nextId, std::memory_order_release);

    const auto deadline = std::chrono::steady_clock::now() + timeout;

    // Never retry mutating requests automatically.
    if (auto writeRes = impl_->writeFrameWithDeadline(reqJsonRes.value(), deadline); !writeRes.hasValue()) {
        impl_->closeLocked();
        return Result<std::string>::err(writeRes.error());
    }

    auto respFrameRes = impl_->readFrameWithDeadline(deadline);
    if (!respFrameRes.hasValue()) {
        impl_->closeLocked();
        return Result<std::string>::err(respFrameRes.error());
    }

    auto respRes = deserializeCommandResponse(respFrameRes.value());
    if (!respRes.hasValue() || respRes.value().requestId != nextId) {
        impl_->closeLocked();
        return Result<std::string>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "Malformed CommandResponse or mismatched requestId from server",
            0,
            "ipc.client.response_invalid",
        });
    }

    const CommandResponse& resp = respRes.value();
    if (!resp.ok) {
        return Result<std::string>::err(Error{
            resp.errorCode,
            resp.errorMessage,
            resp.win32Error,
            "ipc.client.remote_error",
        });
    }

    return Result<std::string>::ok(resp.resultJson);
}

Result<std::string> NamedPipeClient::executeCommand(
    PrivilegedCommand command,
    std::string_view paramsJson,
    std::chrono::milliseconds timeout) {
    const std::string_view wireName = privilegedCommandWireName(command);
    if (wireName.empty()) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Invalid PrivilegedCommand enum value",
            0,
            "ipc.client.bad_enum",
        });
    }

    const std::string_view pView = paramsJson.empty() ? std::string_view("{}") : paramsJson;
    const json parsedParams = json::parse(pView.begin(), pView.end(), nullptr, false);
    if (parsedParams.is_discarded() || !parsedParams.is_object()) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "paramsJson must be a valid JSON object",
            0,
            "ipc.client.bad_params",
        });
    }

    const json envelope = {
        {"command", std::string(wireName)},
        {"params", parsedParams},
    };
    return sendRequest(envelope.dump(-1, ' ', false, json::error_handler_t::replace), timeout);
}

void NamedPipeClient::close() {
    impl_->closeRequested.store(true, std::memory_order_release);
    if (impl_->cancelEvent.handle != nullptr) {
        (void)SetEvent(impl_->cancelEvent.handle);
    }
    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    impl_->closeLocked();
}

ClientState NamedPipeClient::state() const noexcept {
    return impl_->state.load(std::memory_order_acquire);
}

uint64_t NamedPipeClient::lastRequestId() const noexcept {
    return impl_->lastRequestId.load(std::memory_order_acquire);
}

} // namespace lcc::ipc
