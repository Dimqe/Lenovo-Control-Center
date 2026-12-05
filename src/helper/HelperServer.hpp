#pragma once

#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/ipc/NamedPipeServer.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace lcc::helper {

/// Meaningful exit codes returned by legion-helper.exe.
enum class HelperExitCode : int {
    Ok = 0,
    InvalidArguments = 2,
    InitializationFailed = 3,
    PipeCreateFailed = 4,
    ConnectTimeout = 5,
    SecurityViolation = 6,
    InternalError = 7,
};

/// Specific lifecycle reason why HelperServer::run() stopped.
enum class HelperStopReason : uint8_t {
    ClientDisconnected = 0,
    IdleTimeout = 1,
    ShutdownRequested = 2,
    ConnectTimeout = 3,
    SecurityViolation = 4,
    PipeCreateFailed = 5,
    InvalidConfig = 6,
    InternalError = 7,
};

/// Parsed command-line options for legion-helper.exe (strictly zero secrets in CLI).
struct HelperCliOptions {
    std::string pipeId;
};

/// Parses argv strictly expecting ONLY:
///   argv[0] = executable path
///   argv[1] = "--pipe-id=<canonical-lowercase-uuid>"
/// Rejects missing, duplicate, malformed, unknown, or extra arguments.
[[nodiscard]] Result<HelperCliOptions> parseHelperCommandLine(std::span<const std::string_view> args);

/// Narrow, injectable interface for executing a single allowlisted, schema-validated
/// privileged command inside legion-helper.exe.
class IHelperCommandHandler {
public:
    virtual ~IHelperCommandHandler() = default;

    [[nodiscard]] virtual PrivilegedCommand supportedCommand() const noexcept = 0;

    /// Executes the pre-validated command and returns UTF-8 JSON result payload or Error.
    /// Invoked outside all internal HelperServer locks.
    [[nodiscard]] virtual Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) = 0;
};

/// Configuration for HelperServer (all strings UTF-8; zero <windows.h> types exposed).
struct HelperServerConfig {
    static constexpr std::chrono::seconds kDefaultConnectTimeout{30};
    static constexpr std::chrono::seconds kDefaultHandshakeTimeout{10};
    static constexpr std::chrono::seconds kDefaultIdleTimeout{60};

    uint32_t sessionId{0};
    std::string pipeId;
    std::string allowedUserSid;
    std::string expectedUiExecutablePath;
    std::string pinnedCertSha256;
    /// Effective ONLY in Debug builds compiled with LCC_ALLOW_UNSIGNED_IPC_DEV=ON.
    /// Ignored (forced false at compile time) in Release builds.
    bool allowUnsignedDev{false};

    std::chrono::milliseconds connectTimeout{kDefaultConnectTimeout};
    std::chrono::milliseconds handshakeTimeout{kDefaultHandshakeTimeout};
    std::chrono::milliseconds idleTimeout{kDefaultIdleTimeout};

    /// Optional hook invoked immediately after NamedPipeServer::listen() succeeds
    /// (useful for deterministic test synchronization without sleeping).
    std::function<void(const std::string& pipeName)> onListening;

    /// Optional custom identity inspector (nullptr uses production Win32ProcessIdentityInspector).
    std::shared_ptr<const lcc::ipc::IProcessIdentityInspector> identityInspector;
};

/// Final outcome returned by HelperServer::run().
struct HelperRunResult {
    HelperExitCode exitCode{HelperExitCode::Ok};
    HelperStopReason stopReason{HelperStopReason::ClientDisconnected};
    uint64_t processedRequests{0};
    Error lastError{ErrorCode::None, {}, 0, {}};
};

/// Elevated helper server hosting one exclusive, mutually authenticated LCC-006 Named Pipe
/// session and dispatching strictly allowlisted commands with a 60-second monotonic idle timeout.
///
/// Security & lifecycle guarantees:
/// - Always verifies the connecting UI peer as PeerRole::UiClient with requireElevated = false,
///   same Windows Session ID, same User SID, canonical <InstallDir>\legion-ui.exe path, and
///   mandatory WinVerifyTrust + pinned SHA-256 thumbprint in Release builds.
/// - Never executes a command before mutual peer verification and session handshake succeed.
/// - Dispatches ONLY commands validated by CommandAllowlistValidator (7 frozen commands).
/// - Unregistered commands return a typed ErrorCode::NotFound error (never fake success).
/// - Uncaught handler exceptions map to ErrorCode::InternalError without leaking secrets.
/// - Resets the monotonic idle timer ONLY after a valid, authenticated, allowlisted request
///   completes dispatch (unauthenticated, malformed, or unauthorized traffic cannot keep
///   the helper alive).
/// - shutdown() is thread-safe and idempotent: cancels pending overlapped pipe I/O and drains
///   kernel IRPs via NamedPipeServer::stop() without calling FlushFileBuffers.
class HelperServer final {
public:
    explicit HelperServer(HelperServerConfig config);
    ~HelperServer();

    HelperServer(const HelperServer&) = delete;
    HelperServer& operator=(const HelperServer&) = delete;
    HelperServer(HelperServer&&) = delete;
    HelperServer& operator=(HelperServer&&) = delete;

    /// Builds the production HelperServerConfig from the live Windows process session,
    /// User SID, sibling canonical <HelperDir>\legion-ui.exe path, and compile-time
    /// Release Authenticode policy.
    [[nodiscard]] static Result<HelperServerConfig> createProductionConfig(std::string pipeId);

    /// Builds the enforced client verification policy (PeerRole::UiClient, requireElevated=false).
    [[nodiscard]] static lcc::ipc::PeerVerificationPolicy buildUiClientPolicy(
        const HelperServerConfig& config);

    /// Registers a command handler for one of the 7 frozen PrivilegedCommand values.
    /// Rejects null handlers, unknown enum values, and duplicate registrations.
    [[nodiscard]] Result<void> registerHandler(std::shared_ptr<IHelperCommandHandler> handler);

    /// Returns true if a handler is registered for `command`.
    [[nodiscard]] bool hasHandler(PrivilegedCommand command) const;

    /// Runs the full helper lifecycle synchronously on the calling thread:
    /// listen -> accept & verify UI peer -> handshake -> serve authenticated requests until
    /// disconnect, idle timeout, security violation, or shutdown().
    [[nodiscard]] HelperRunResult run();

    /// Thread-safe, idempotent shutdown: interrupts pending connect/read/write overlapped I/O
    /// and closes the pipe safely without FlushFileBuffers.
    void shutdown();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] uint64_t processedRequestCount() const noexcept;

private:
    [[nodiscard]] Result<std::string> dispatchValidatedCommand(
        const lcc::ipc::ValidatedCommand& command);

    HelperServerConfig config_;

    mutable std::mutex handlersMutex_;
    std::unordered_map<PrivilegedCommand, std::shared_ptr<IHelperCommandHandler>> handlers_;

    mutable std::mutex serverMutex_;
    std::shared_ptr<lcc::ipc::NamedPipeServer> activeServer_;

    std::atomic<bool> shutdownRequested_{false};
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> processedRequests_{0};
};

} // namespace lcc::helper
