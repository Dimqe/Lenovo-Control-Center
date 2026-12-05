#pragma once

#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IIpcChannel.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace lcc::helper {

/// Opaque RAII handle representing a launched legion-helper.exe process (zero <windows.h> types).
class IHelperProcessHandle {
public:
    virtual ~IHelperProcessHandle() = default;

    [[nodiscard]] virtual uint32_t pid() const noexcept = 0;
    [[nodiscard]] virtual bool isRunning() const noexcept = 0;

    /// Waits up to `timeout` for the helper process to terminate.
    /// Returns true if the process exited within `timeout`, false if still running.
    [[nodiscard]] virtual bool waitForExit(std::chrono::milliseconds timeout) noexcept = 0;

    /// Returns the process exit code if it has terminated, or std::nullopt if still running.
    [[nodiscard]] virtual std::optional<uint32_t> exitCode() const noexcept = 0;
};

/// Launch parameters passed to IHelperLauncher (strictly zero secrets in CLI arguments).
struct HelperLaunchSpec {
    std::string helperExecutablePath; // Canonical <InstallDir>\legion-helper.exe
    std::string pipeId;               // Non-secret canonical lowercase RFC 4122 UUID
    std::string arguments;            // Exact "--pipe-id=<uuid>"
};

/// Narrow abstraction for launching legion-helper.exe with elevation.
/// Production uses Win32 ShellExecuteExW("runas"); tests may inject an in-process launcher
/// hosting a real HelperServer over live Windows Named Pipes without triggering UAC prompts.
class IHelperLauncher {
public:
    virtual ~IHelperLauncher() = default;

    [[nodiscard]] virtual Result<std::unique_ptr<IHelperProcessHandle>> launchElevated(
        const HelperLaunchSpec& spec) = 0;
};

/// Configuration for PrivilegedActionClient (all strings UTF-8; zero <windows.h> types exposed).
struct PrivilegedActionClientConfig {
    static constexpr std::chrono::seconds kDefaultConnectTimeout{30};
    static constexpr std::chrono::seconds kDefaultStandardRequestTimeout{15};
    static constexpr std::chrono::seconds kDefaultCleanerRequestTimeout{60};
    static constexpr std::chrono::milliseconds kDefaultConnectPollSlice{100};
    static constexpr std::chrono::milliseconds kDefaultShutdownGrace{500};

    uint32_t sessionId{0};
    std::string currentUserSid;
    std::string helperExecutablePath;
    std::string pinnedCertSha256;
    /// Effective ONLY in Debug builds compiled with LCC_ALLOW_UNSIGNED_IPC_DEV=ON.
    /// Unconditionally ignored (forced false at compile time) in Release builds.
    bool allowUnsignedDev{false};

    std::chrono::milliseconds connectTimeout{kDefaultConnectTimeout};
    std::chrono::milliseconds standardRequestTimeout{kDefaultStandardRequestTimeout};
    std::chrono::milliseconds cleanerRequestTimeout{kDefaultCleanerRequestTimeout};
    std::chrono::milliseconds connectPollSlice{kDefaultConnectPollSlice};
    std::chrono::milliseconds shutdownGrace{kDefaultShutdownGrace};

    /// Optional overrides (nullptr uses production ShellExecuteExW("runas") + Win32ProcessIdentityInspector).
    std::shared_ptr<IHelperLauncher> launcher;
    std::shared_ptr<const lcc::ipc::IProcessIdentityInspector> identityInspector;
};

/// Layer 4 UI-side client implementing the frozen lcc::IPrivilegedActionClient contract
/// (ARCHITECTURE.md §6.1, SECURITY.md §3, TASKS.md LCC-007).
///
/// Security & reliability guarantees:
/// - Requests UAC elevation strictly on demand via ShellExecuteExW("runas") passing ONLY
///   non-secret `--pipe-id=<uuid>` (zero secrets in argv or environment).
/// - Never treats successful process launch as proof of authentication: verifies the connected
///   helper peer via LCC-006 NamedPipeClient + MutualSecurityVerifier (PeerRole::ElevatedHelperServer,
///   requireElevated = true, canonical path, User SID, Session ID, Release Authenticode + SHA-256 pin).
/// - Maps UAC cancellation (ERROR_CANCELLED / 1223) cleanly to ErrorCode::ElevationCancelled.
/// - Enforces documented timeouts: 30 s connect, 15 s standard requests, 60 s cleaner.purge_windows_temp.
/// - Never automatically retries mutating commands (eliminates duplicate-execution hazards).
/// - Monitors the helper process handle during connect and on transport errors so early helper exit
///   or crash returns ErrorCode::IpcConnectionFailed promptly without stalling the caller.
/// - Thread-safe shutdown() cancels in-flight overlapped IPC immediately without deadlocking.
/// - Performs blocking UAC/IPC I/O and MUST NEVER be called on the UI thread.
class PrivilegedActionClient final : public lcc::IPrivilegedActionClient {
public:
    explicit PrivilegedActionClient(PrivilegedActionClientConfig config);
    ~PrivilegedActionClient() override;

    PrivilegedActionClient(const PrivilegedActionClient&) = delete;
    PrivilegedActionClient& operator=(const PrivilegedActionClient&) = delete;
    PrivilegedActionClient(PrivilegedActionClient&&) = delete;
    PrivilegedActionClient& operator=(PrivilegedActionClient&&) = delete;

    /// Builds production configuration from live Windows Session ID, current User SID,
    /// canonical sibling `<UiDir>\legion-helper.exe`, and compile-time Release Authenticode policy.
    [[nodiscard]] static Result<PrivilegedActionClientConfig> createProductionConfig();

    /// Generates a cryptographically random canonical lowercase RFC 4122 UUID v4 (BCryptGenRandom)
    /// suitable for `--pipe-id=<uuid>`.
    [[nodiscard]] static Result<std::string> generateUuidV4PipeId();

    /// Builds the strict server verification policy (PeerRole::ElevatedHelperServer, requireElevated=true).
    [[nodiscard]] static lcc::ipc::PeerVerificationPolicy buildHelperServerPolicy(
        const PrivilegedActionClientConfig& config);

    /// Returns the configured IPC request timeout for `command`
    /// (60 s for CleanerPurgeWindowsTemp; 15 s for all other allowlisted commands).
    [[nodiscard]] std::chrono::milliseconds requestTimeoutForCommand(
        PrivilegedCommand command) const noexcept;

    /// Executes an allowlisted privileged command, launching legion-helper.exe on demand if no
    /// active authenticated session exists. Never auto-retries mutating commands.
    [[nodiscard]] Result<std::string> execute(
        PrivilegedCommand command,
        std::string_view paramsJson) override;

    /// Returns true if an authenticated helper channel is open and the helper process is alive.
    [[nodiscard]] bool isHelperActive() const override;

    /// Thread-safe, idempotent shutdown: interrupts any in-flight connect/request, closes IPC,
    /// waits briefly for clean helper exit, and releases the helper process handle.
    void shutdown() override;

    /// Returns the PID of the currently active helper process, or 0 if none.
    [[nodiscard]] uint32_t activeHelperPid() const noexcept;

private:
    [[nodiscard]] Result<void> ensureAuthenticatedSessionLocked();
    void resetSessionLocked(bool waitForGracefulExit) noexcept;

    PrivilegedActionClientConfig config_;
    std::shared_ptr<IHelperLauncher> launcher_;

    mutable std::mutex execMutex_;

    // Lightweight mutex guarding only pointers/handles so shutdown() and isHelperActive()
    // never block behind an in-flight execute().
    mutable std::mutex stateMutex_;
    std::shared_ptr<lcc::IIpcChannel> activeChannel_;
    std::shared_ptr<IHelperProcessHandle> activeProcess_;
    std::string activePipeId_;

    std::atomic<bool> shutdownRequested_{false};
};

} // namespace lcc::helper
