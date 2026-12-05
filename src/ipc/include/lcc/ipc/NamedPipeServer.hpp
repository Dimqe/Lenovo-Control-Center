#pragma once

#include "lcc/contracts/Result.hpp"
#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/ipc/IpcSessionState.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lcc::ipc {

enum class ServerState : uint8_t {
    Idle = 0,
    Listening = 1,
    ConnectedUnverified = 2,
    Authenticated = 3,
    Closed = 4,
};

struct NamedPipeServerConfig {
    uint32_t sessionId{0};
    std::string pipeId;
    std::string allowedUserSid;
    PeerVerificationPolicy clientPolicy;
    uint32_t idleTimeoutSeconds{60};
    size_t maxNoncesPerSession{IpcSessionState::kDefaultMaxNoncesPerSession};
    std::shared_ptr<const IProcessIdentityInspector> identityInspector;
};

/// Server callback invoked ONLY for mutually authenticated, session-verified,
/// allowlist-validated commands. Executed outside internal transport locks.
using ServerCommandHandler = std::function<Result<std::string>(const ValidatedCommand&)>;

/// Overlapped Win32 Named Pipe server implementing the LCC security perimeter
/// (ARCHITECTURE.md §6.1, SECURITY.md §3).
///
/// Security state machine:
///   Idle -> Listening (FILE_FLAG_FIRST_PIPE_INSTANCE, maxInstances=1, PIPE_REJECT_REMOTE_CLIENTS,
///                      PipeDacl)
///        -> ConnectedUnverified (ConnectNamedPipe -> GetNamedPipeClientProcessId ->
///                                MutualSecurityVerifier::verifyPeer -> read HandshakeHello)
///        -> Authenticated (beginHandshake BCryptGenRandom 128-bit token -> write HandshakeAck)
///        -> Closed (on security violation, disconnect, timeout, or stop())
///
/// Guarantees:
/// - No handshake.ack is EVER sent prior to successful peer identity verification.
/// - Every frame enforces the 256 KB hard cap before payload allocation.
/// - Every command enforces session token, monotonic requestId, unique nonce, and 7-command allowlist.
/// - stop() safely cancels any in-flight overlapped I/O via CancelIoEx + draining before handle teardown.
class NamedPipeServer final {
public:
    explicit NamedPipeServer(NamedPipeServerConfig config);
    ~NamedPipeServer();

    NamedPipeServer(const NamedPipeServer&) = delete;
    NamedPipeServer& operator=(const NamedPipeServer&) = delete;

    /// Validates pipeId/DACL and creates the exclusive first Named Pipe instance.
    [[nodiscard]] Result<void> listen();

    /// Waits for one client connection, retrieves peer PID from the connected pipe handle,
    /// verifies peer identity fail-closed, reads HandshakeHello, generates a 128-bit sessionToken,
    /// and transmits HandshakeAck.
    [[nodiscard]] Result<ProcessIdentitySnapshot> acceptAndAuthenticate(
        std::chrono::milliseconds connectTimeout,
        std::chrono::milliseconds handshakeTimeout);

    /// Serves a single authenticated command request, enforcing framing, session state, and allowlist.
    [[nodiscard]] Result<void> serveOneRequest(
        const ServerCommandHandler& handler,
        std::chrono::milliseconds ioTimeout);

    /// Serves requests until clean disconnect, idle timeout, security violation, or stop().
    [[nodiscard]] Result<void> runSessionLoop(
        const ServerCommandHandler& handler,
        std::chrono::milliseconds idleTimeout);

    /// Thread-safe shutdown: signals cancellation, drains any active overlapped I/O, scrubs
    /// session state, disconnects, and closes the pipe handle. Idempotent.
    void stop();

    [[nodiscard]] ServerState state() const noexcept;
    [[nodiscard]] std::string pipeName() const;
    [[nodiscard]] bool isHandshakeAckSent() const noexcept;
    [[nodiscard]] SessionLifecycle sessionLifecycle() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::ipc
