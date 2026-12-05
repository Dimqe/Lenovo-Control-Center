#pragma once

#include "lcc/contracts/IIpcChannel.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace lcc::ipc {

enum class ClientState : uint8_t {
    Disconnected = 0,
    Connecting = 1,
    Authenticated = 2,
    Closed = 3,
};

struct NamedPipeClientConfig {
    uint32_t sessionId{0};
    std::string pipeId;
    PeerVerificationPolicy serverPolicy;
    std::string clientName{"legion-ui"};
    std::shared_ptr<const IProcessIdentityInspector> identityInspector;
};

/// Overlapped Win32 Named Pipe client implementing the frozen lcc::IIpcChannel contract
/// (ARCHITECTURE.md §6.1, SECURITY.md §3).
///
/// Security & Threading Guarantees:
/// - Connects strictly to \\.\pipe\LegionControlCenter_v1_<sessionId>_<pipeId> with
///   least-privilege read/write access and SECURITY_IDENTIFICATION (prevents token impersonation).
/// - Retrieves server PID from the connected handle via GetNamedPipeServerProcessId and verifies
///   server identity via MutualSecurityVerifier BEFORE sending HandshakeHello or trusting HandshakeAck.
/// - Handles 128-bit pipe-negotiated sessionToken, monotonic requestId, and BCryptGenRandom
///   per-request nonces transparently inside sendRequest().
/// - Serializes concurrent sendRequest() calls to preserve monotonic requestId ordering.
/// - Never automatically retries mutating requests.
/// - close() is thread-safe and wakes any in-flight connect()/sendRequest() via cancellation event,
///   draining overlapped I/O via CancelIoEx + GetOverlappedResult(..., TRUE) before closing handles.
class NamedPipeClient final : public lcc::IIpcChannel {
public:
    explicit NamedPipeClient(NamedPipeClientConfig config);
    ~NamedPipeClient() override;

    NamedPipeClient(const NamedPipeClient&) = delete;
    NamedPipeClient& operator=(const NamedPipeClient&) = delete;

    /// Connects to the Named Pipe, verifies server identity fail-closed, and completes
    /// handshake.hello / handshake.ack within `timeout`.
    [[nodiscard]] Result<void> connect(std::chrono::milliseconds timeout) override;

    /// Sends an authenticated command request over the channel.
    /// `jsonPayload` must be a UTF-8 JSON object containing:
    ///   `{"command": "<allowlisted-wire-name>", "params": { ... }}`
    /// Returns the server's `resultJson` on success or the structured Error on failure.
    [[nodiscard]] Result<std::string> sendRequest(
        std::string_view jsonPayload,
        std::chrono::milliseconds timeout) override;

    /// Convenience helper encoding a typed PrivilegedCommand + paramsJson and calling sendRequest().
    [[nodiscard]] Result<std::string> executeCommand(
        PrivilegedCommand command,
        std::string_view paramsJson,
        std::chrono::milliseconds timeout);

    /// Thread-safe shutdown: cancels in-flight I/O, drains kernel IRPs, scrubs sessionToken,
    /// and closes the pipe handle. Idempotent.
    void close() override;

    [[nodiscard]] ClientState state() const noexcept;
    [[nodiscard]] uint64_t lastRequestId() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::ipc
