#include "PrivilegedActionClient.hpp"

#include "HelperServer.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/IpcSessionState.hpp"
#include "lcc/ipc/NamedPipeClient.hpp"
#include "lcc/ipc/PipeDacl.hpp"
#include "lcc/services/Logger.hpp"

#include <nlohmann/json.hpp>
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <utility>

namespace lcc::helper {

namespace {

using json = nlohmann::json;

struct UniqueWinHandle {
    HANDLE handle{INVALID_HANDLE_VALUE};

    UniqueWinHandle() = default;
    explicit UniqueWinHandle(HANDLE h) noexcept : handle(h) {}
    ~UniqueWinHandle() {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
    UniqueWinHandle(const UniqueWinHandle&) = delete;
    UniqueWinHandle& operator=(const UniqueWinHandle&) = delete;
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
            "Invalid UTF-8 string for Windows API",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.utf8_to_wide",
        });
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS,
            utf8.data(), static_cast<int>(utf8.size()),
            out.data(), needed) != needed) {
        return Result<std::wstring>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to convert UTF-8 string to UTF-16",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.utf8_to_wide_write",
        });
    }
    return Result<std::wstring>::ok(std::move(out));
}

Result<std::string> wideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return Result<std::string>::ok(std::string{});
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to convert Windows path to UTF-8",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.wide_to_utf8",
        });
    }
    std::string out(static_cast<size_t>(needed), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS,
            wide.data(), static_cast<int>(wide.size()),
            out.data(), needed, nullptr, nullptr) != needed) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to write UTF-8 Windows path",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.wide_to_utf8_write",
        });
    }
    return Result<std::string>::ok(std::move(out));
}

Result<std::string> resolveSiblingHelperCanonicalPath() {
    std::wstring modulePath(MAX_PATH, L'\0');
    DWORD len = 0;
    while (true) {
        len = GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        if (len == 0) {
            return Result<std::string>::err(Error{
                ErrorCode::SystemApiFailed,
                "GetModuleFileNameW failed while locating legion-helper.exe",
                static_cast<uint32_t>(GetLastError()),
                "helper.client.resolve_path.module_name",
            });
        }
        if (len < modulePath.size() - 1) {
            modulePath.resize(len);
            break;
        }
        if (modulePath.size() >= 32768u) {
            return Result<std::string>::err(Error{
                ErrorCode::SystemApiFailed,
                "Executable path exceeds maximum supported length",
                0,
                "helper.client.resolve_path.too_long",
            });
        }
        modulePath.resize(modulePath.size() * 2u);
    }

    HANDLE rawFile = CreateFileW(
        modulePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (rawFile == INVALID_HANDLE_VALUE) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to open current executable for canonical path resolution",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.resolve_path.open_self",
        });
    }
    UniqueWinHandle selfFile(rawFile);

    const DWORD needed = GetFinalPathNameByHandleW(selfFile.handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "GetFinalPathNameByHandleW failed for current executable",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.resolve_path.final_path_len",
        });
    }
    std::wstring finalPathW(static_cast<size_t>(needed), L'\0');
    const DWORD written = GetFinalPathNameByHandleW(
        selfFile.handle, finalPathW.data(), needed, FILE_NAME_NORMALIZED);
    if (written == 0 || written >= needed) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "GetFinalPathNameByHandleW failed reading canonical executable path",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.resolve_path.final_path",
        });
    }
    finalPathW.resize(written);

    auto utf8SelfRes = wideToUtf8(finalPathW);
    if (!utf8SelfRes.hasValue()) {
        return Result<std::string>::err(std::move(utf8SelfRes).error());
    }
    auto normSelfRes = lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(utf8SelfRes.value());
    if (!normSelfRes.hasValue()) {
        return Result<std::string>::err(std::move(normSelfRes).error());
    }

    std::filesystem::path dir = std::filesystem::path(normSelfRes.value()).parent_path();
    std::filesystem::path helperPath = dir / "legion-helper.exe";
    return lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(helperPath.string());
}

class Win32HelperProcessHandle final : public IHelperProcessHandle {
public:
    explicit Win32HelperProcessHandle(HANDLE processHandle) noexcept
        : handle_(processHandle)
        , pid_(processHandle != nullptr && processHandle != INVALID_HANDLE_VALUE
                   ? static_cast<uint32_t>(GetProcessId(processHandle))
                   : 0u) {}

    ~Win32HelperProcessHandle() override {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = nullptr;
        }
    }

    uint32_t pid() const noexcept override { return pid_; }

    bool isRunning() const noexcept override {
        if (handle_ == nullptr || handle_ == INVALID_HANDLE_VALUE) {
            return false;
        }
        return WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT;
    }

    bool waitForExit(std::chrono::milliseconds timeout) noexcept override {
        if (handle_ == nullptr || handle_ == INVALID_HANDLE_VALUE) {
            return true;
        }
        const DWORD waitMs = timeout.count() <= 0
            ? 0u
            : static_cast<DWORD>(std::min<int64_t>(timeout.count(), 0x7FFFFFFE));
        return WaitForSingleObject(handle_, waitMs) == WAIT_OBJECT_0;
    }

    std::optional<uint32_t> exitCode() const noexcept override {
        if (handle_ == nullptr || handle_ == INVALID_HANDLE_VALUE) {
            return std::nullopt;
        }
        if (WaitForSingleObject(handle_, 0) != WAIT_OBJECT_0) {
            return std::nullopt;
        }
        DWORD code = 0;
        if (!GetExitCodeProcess(handle_, &code) || code == STILL_ACTIVE) {
            return std::nullopt;
        }
        return static_cast<uint32_t>(code);
    }

private:
    HANDLE handle_{nullptr};
    uint32_t pid_{0};
};

class Win32ShellExecuteHelperLauncher final : public IHelperLauncher {
public:
    Result<std::unique_ptr<IHelperProcessHandle>> launchElevated(
        const HelperLaunchSpec& spec) override {
        if (!lcc::ipc::isValidPipeId(spec.pipeId)) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::InvalidArgument,
                "Refusing to launch helper with invalid pipeId",
                0,
                "helper.launcher.invalid_pipe_id",
            });
        }
        const std::string expectedArg = "--pipe-id=" + spec.pipeId;
        if (spec.arguments != expectedArg) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::InvalidArgument,
                "Refusing to launch helper with non-standard command-line arguments",
                0,
                "helper.launcher.invalid_args",
            });
        }

        auto normPathRes = lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(
            spec.helperExecutablePath);
        if (!normPathRes.hasValue()) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(std::move(normPathRes).error());
        }

        auto widePathRes = utf8ToWide(normPathRes.value());
        if (!widePathRes.hasValue()) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(std::move(widePathRes).error());
        }
        const DWORD attrs = GetFileAttributesW(widePathRes.value().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::NotFound,
                "legion-helper.exe was not found at expected installation path",
                static_cast<uint32_t>(GetLastError()),
                "helper.launcher.exe_not_found",
            });
        }

        const std::filesystem::path dirPath =
            std::filesystem::path(normPathRes.value()).parent_path();
        auto wideDirRes = utf8ToWide(dirPath.string());
        auto wideArgsRes = utf8ToWide(spec.arguments);
        if (!wideDirRes.hasValue() || !wideArgsRes.hasValue()) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::InvalidArgument,
                "Failed to encode helper launch parameters",
                0,
                "helper.launcher.wide_args",
            });
        }

        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(SHELLEXECUTEINFOW);
        // SEE_MASK_NOCLOSEPROCESS returns hProcess for crash monitoring;
        // SEE_MASK_FLAG_NO_UI prevents ShellExecute error popups while still showing Windows UAC consent.
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"runas";
        sei.lpFile = widePathRes.value().c_str();
        sei.lpParameters = wideArgsRes.value().c_str();
        sei.lpDirectory = wideDirRes.value().c_str();
        sei.nShow = SW_HIDE;

        if (!ShellExecuteExW(&sei)) {
            const DWORD err = GetLastError();
            if (err == ERROR_CANCELLED) {
                return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                    ErrorCode::ElevationCancelled,
                    "UAC elevation prompt was cancelled by the user",
                    static_cast<uint32_t>(err),
                    "helper.launcher.uac_cancelled",
                });
            }
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                    ErrorCode::NotFound,
                    "legion-helper.exe could not be located by ShellExecuteExW",
                    static_cast<uint32_t>(err),
                    "helper.launcher.not_found",
                });
            }
            if (err == ERROR_ACCESS_DENIED) {
                return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                    ErrorCode::AccessDenied,
                    "Access denied launching legion-helper.exe",
                    static_cast<uint32_t>(err),
                    "helper.launcher.access_denied",
                });
            }
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::SystemApiFailed,
                "ShellExecuteExW failed to launch legion-helper.exe",
                static_cast<uint32_t>(err),
                "helper.launcher.shellexecute_failed",
            });
        }

        if (sei.hProcess == nullptr || sei.hProcess == INVALID_HANDLE_VALUE) {
            return Result<std::unique_ptr<IHelperProcessHandle>>::err(Error{
                ErrorCode::SystemApiFailed,
                "ShellExecuteExW succeeded without returning a monitorable process handle",
                0,
                "helper.launcher.missing_process_handle",
            });
        }

        return Result<std::unique_ptr<IHelperProcessHandle>>::ok(
            std::make_unique<Win32HelperProcessHandle>(sei.hProcess));
    }
};

bool isSessionFatalError(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::IpcConnectionFailed:
        case ErrorCode::IpcSecurityViolation:
        case ErrorCode::Timeout:
        case ErrorCode::Cancelled:
        case ErrorCode::SystemApiFailed:
            return true;
        default:
            return false;
    }
}

} // namespace

Result<PrivilegedActionClientConfig> PrivilegedActionClient::createProductionConfig() {
    DWORD sessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId)) {
        return Result<PrivilegedActionClientConfig>::err(Error{
            ErrorCode::SystemApiFailed,
            "ProcessIdToSessionId failed for UI client",
            static_cast<uint32_t>(GetLastError()),
            "helper.client.config.session_id",
        });
    }

    auto sidRes = lcc::ipc::PipeDacl::currentProcessUserSid();
    if (!sidRes.hasValue()) {
        return Result<PrivilegedActionClientConfig>::err(std::move(sidRes).error());
    }

    auto helperPathRes = resolveSiblingHelperCanonicalPath();
    if (!helperPathRes.hasValue()) {
        return Result<PrivilegedActionClientConfig>::err(std::move(helperPathRes).error());
    }

    PrivilegedActionClientConfig cfg;
    cfg.sessionId = static_cast<uint32_t>(sessionId);
    cfg.currentUserSid = std::move(sidRes).value();
    cfg.helperExecutablePath = std::move(helperPathRes).value();
    cfg.pinnedCertSha256 = lcc::ipc::MutualSecurityVerifier::configuredReleaseCertPin();
    cfg.allowUnsignedDev = lcc::ipc::MutualSecurityVerifier::isUnsignedDevAllowedInBuild();
    cfg.connectTimeout = PrivilegedActionClientConfig::kDefaultConnectTimeout;
    cfg.standardRequestTimeout = PrivilegedActionClientConfig::kDefaultStandardRequestTimeout;
    cfg.cleanerRequestTimeout = PrivilegedActionClientConfig::kDefaultCleanerRequestTimeout;
    return Result<PrivilegedActionClientConfig>::ok(std::move(cfg));
}

Result<std::string> PrivilegedActionClient::generateUuidV4PipeId() {
    std::array<uint8_t, 16> bytes{};
    auto rngRes = lcc::ipc::IpcSessionState::systemRandomBytes(bytes);
    if (!rngRes.hasValue()) {
        return Result<std::string>::err(std::move(rngRes).error());
    }

    // RFC 4122 version 4 and variant 10xx bits.
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0Fu) | 0x40u);
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3Fu) | 0x80u);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string uuid;
    uuid.reserve(36u);
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            uuid.push_back('-');
        }
        uuid.push_back(kHex[(bytes[i] >> 4u) & 0x0Fu]);
        uuid.push_back(kHex[bytes[i] & 0x0Fu]);
    }
    return Result<std::string>::ok(std::move(uuid));
}

lcc::ipc::PeerVerificationPolicy PrivilegedActionClient::buildHelperServerPolicy(
    const PrivilegedActionClientConfig& config) {
    lcc::ipc::PeerVerificationPolicy policy;
    policy.expectedRole = lcc::ipc::PeerRole::ElevatedHelperServer;
    policy.requireElevated = true; // Helper MUST be elevated (TokenElevation != 0)
    policy.expectedSessionId = config.sessionId;
    policy.expectedUserSid = config.currentUserSid;
    policy.expectedCanonicalPath = config.helperExecutablePath;
    policy.pinnedCertSha256 = config.pinnedCertSha256;
    policy.allowUnsignedDev =
        config.allowUnsignedDev && lcc::ipc::MutualSecurityVerifier::isUnsignedDevAllowedInBuild();
    return policy;
}

PrivilegedActionClient::PrivilegedActionClient(PrivilegedActionClientConfig config)
    : config_(std::move(config))
    , launcher_(config_.launcher ? config_.launcher : std::make_shared<Win32ShellExecuteHelperLauncher>()) {}

PrivilegedActionClient::~PrivilegedActionClient() {
    shutdown();
}

std::chrono::milliseconds PrivilegedActionClient::requestTimeoutForCommand(
    PrivilegedCommand command) const noexcept {
    if (command == PrivilegedCommand::CleanerPurgeWindowsTemp) {
        return config_.cleanerRequestTimeout;
    }
    return config_.standardRequestTimeout;
}

void PrivilegedActionClient::resetSessionLocked(bool waitForGracefulExit) noexcept {
    std::shared_ptr<lcc::IIpcChannel> ch;
    std::shared_ptr<IHelperProcessHandle> proc;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        ch = std::move(activeChannel_);
        proc = std::move(activeProcess_);
        activePipeId_.clear();
    }

    if (ch) {
        ch->close();
    }
    if (proc && waitForGracefulExit && proc->isRunning() && config_.shutdownGrace.count() > 0) {
        (void)proc->waitForExit(config_.shutdownGrace);
    }
}

Result<void> PrivilegedActionClient::ensureAuthenticatedSessionLocked() {
    // 1. Reuse existing authenticated session ONLY if helper process is still alive.
    {
        std::shared_ptr<lcc::IIpcChannel> ch;
        std::shared_ptr<IHelperProcessHandle> proc;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            ch = activeChannel_;
            proc = activeProcess_;
        }
        if (ch && proc) {
            auto* pipeClient = dynamic_cast<lcc::ipc::NamedPipeClient*>(ch.get());
            const bool channelAuth =
                (pipeClient != nullptr && pipeClient->state() == lcc::ipc::ClientState::Authenticated);
            if (channelAuth && proc->isRunning()) {
                return Result<void>::ok();
            }
            // Helper exited (e.g. after 60 s idle timeout) or channel closed -> clean reset before relaunch.
            resetSessionLocked(false);
        }
    }

    if (shutdownRequested_.load(std::memory_order_acquire)) {
        return Result<void>::err(Error{
            ErrorCode::Cancelled,
            "PrivilegedActionClient has been shut down",
            0,
            "helper.client.shutdown",
        });
    }

    if (config_.currentUserSid.empty() || config_.helperExecutablePath.empty()
        || config_.connectTimeout.count() <= 0) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "PrivilegedActionClient configuration is incomplete or invalid",
            0,
            "helper.client.invalid_config",
        });
    }

    auto normHelperPathRes = lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(
        config_.helperExecutablePath);
    if (!normHelperPathRes.hasValue()) {
        return Result<void>::err(std::move(normHelperPathRes).error());
    }

    // 2. Generate fresh non-secret UUID pipeId and launch legion-helper.exe on demand.
    auto pipeIdRes = generateUuidV4PipeId();
    if (!pipeIdRes.hasValue()) {
        return Result<void>::err(std::move(pipeIdRes).error());
    }
    const std::string pipeId = std::move(pipeIdRes).value();

    HelperLaunchSpec spec;
    spec.helperExecutablePath = normHelperPathRes.value();
    spec.pipeId = pipeId;
    spec.arguments = "--pipe-id=" + pipeId;

    auto launchRes = launcher_->launchElevated(spec);
    if (!launchRes.hasValue()) {
        if (auto log = Logger::get()) {
            log->info("On-demand helper launch did not start (errorCode={} win32={})",
                      static_cast<int32_t>(launchRes.error().code),
                      launchRes.error().win32Error);
        }
        return Result<void>::err(std::move(launchRes).error());
    }

    std::shared_ptr<IHelperProcessHandle> procHandle(std::move(launchRes).value());
    if (!procHandle) {
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Helper launcher returned a null process handle",
            0,
            "helper.client.null_process_handle",
        });
    }

    // 3. Connect and mutually authenticate via LCC-006 NamedPipeClient while monitoring helper liveness.
    lcc::ipc::NamedPipeClientConfig clientCfg;
    clientCfg.sessionId = config_.sessionId;
    clientCfg.pipeId = pipeId;
    clientCfg.serverPolicy = buildHelperServerPolicy(config_);
    clientCfg.serverPolicy.expectedCanonicalPath = normHelperPathRes.value();
    clientCfg.identityInspector = config_.identityInspector;

    auto channel = std::make_shared<lcc::ipc::NamedPipeClient>(std::move(clientCfg));
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            channel->close();
            return Result<void>::err(Error{
                ErrorCode::Cancelled,
                "PrivilegedActionClient shut down during helper launch",
                0,
                "helper.client.shutdown_during_launch",
            });
        }
        activeChannel_ = channel;
        activeProcess_ = procHandle;
        activePipeId_ = pipeId;
    }

    auto pipeNameRes = lcc::ipc::buildPipeName(config_.sessionId, pipeId);
    if (!pipeNameRes.hasValue()) {
        resetSessionLocked(false);
        return Result<void>::err(std::move(pipeNameRes).error());
    }
    auto widePipeNameRes = utf8ToWide(pipeNameRes.value());
    if (!widePipeNameRes.hasValue()) {
        resetSessionLocked(false);
        return Result<void>::err(std::move(widePipeNameRes).error());
    }
    const std::wstring& widePipeName = widePipeNameRes.value();

    const auto deadline = std::chrono::steady_clock::now() + config_.connectTimeout;
    const auto pollSlice = config_.connectPollSlice.count() > 0
        ? config_.connectPollSlice
        : PrivilegedActionClientConfig::kDefaultConnectPollSlice;

    // Phase 1: Wait for legion-helper.exe to create its Named Pipe while monitoring helper liveness.
    // Do NOT pass a tiny poll slice to NamedPipeClient::connect(), because once CreateFileW opens
    // the pipe, mutual WinVerifyTrust + handshake MUST receive the full remaining connect budget.
    while (true) {
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            resetSessionLocked(true);
            return Result<void>::err(Error{
                ErrorCode::Cancelled,
                "PrivilegedActionClient shut down while waiting for helper pipe",
                0,
                "helper.client.connect_cancelled",
            });
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            resetSessionLocked(false);
            return Result<void>::err(Error{
                ErrorCode::Timeout,
                "Timed out waiting for elevated helper to create IPC pipe",
                WAIT_TIMEOUT,
                "helper.client.connect_timeout",
            });
        }

        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        const auto slice = std::min(remaining, pollSlice);
        const DWORD waitMs = static_cast<DWORD>(std::max<int64_t>(1, slice.count()));

        if (WaitNamedPipeW(widePipeName.c_str(), waitMs)) {
            break; // Pipe exists and a server instance is ready for CreateFileW!
        }

        const DWORD err = GetLastError();
        if (!procHandle->isRunning()) {
            const auto code = procHandle->exitCode();
            resetSessionLocked(false);
            const bool secExit = code.has_value()
                && *code == static_cast<uint32_t>(HelperExitCode::SecurityViolation);
            return Result<void>::err(Error{
                secExit ? ErrorCode::IpcSecurityViolation : ErrorCode::IpcConnectionFailed,
                secExit
                    ? "Elevated helper terminated due to a security policy violation"
                    : "Elevated helper process terminated before creating IPC pipe",
                code.value_or(0u),
                "helper.client.early_exit",
            });
        }

        if (err == ERROR_FILE_NOT_FOUND) {
            // Helper process is still starting up; wait briefly before re-checking pipe & liveness.
            const auto sleepMs = std::min<int64_t>(15, waitMs);
            Sleep(static_cast<DWORD>(sleepMs));
            continue;
        }
        if (err == ERROR_SEM_TIMEOUT) {
            continue;
        }

        // Unexpected Win32 error (e.g. ERROR_ACCESS_DENIED on pipe) -> hand off to connect() for exact error mapping.
        break;
    }

    // Phase 2: Pipe exists — connect, verify server identity fail-closed, and complete handshake
    // with the full remaining connectTimeout budget.
    const auto remainingAfterPipe = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (remainingAfterPipe.count() <= 0) {
        resetSessionLocked(false);
        return Result<void>::err(Error{
            ErrorCode::Timeout,
            "Timed out before completing helper IPC handshake",
            WAIT_TIMEOUT,
            "helper.client.handshake_timeout",
        });
    }

    auto connRes = channel->connect(remainingAfterPipe);
    if (connRes.hasValue()) {
        if (auto log = Logger::get()) {
            log->info("Authenticated elevated helper session pid={}", procHandle->pid());
        }
        return Result<void>::ok();
    }

    Error err = std::move(connRes).error();
    const bool helperDied = !procHandle->isRunning();
    const auto exitCodeOpt = helperDied ? procHandle->exitCode() : std::nullopt;
    resetSessionLocked(false);

    if (helperDied && err.code == ErrorCode::Timeout) {
        const bool secExit = exitCodeOpt.has_value()
            && *exitCodeOpt == static_cast<uint32_t>(HelperExitCode::SecurityViolation);
        return Result<void>::err(Error{
            secExit ? ErrorCode::IpcSecurityViolation : ErrorCode::IpcConnectionFailed,
            secExit
                ? "Elevated helper terminated due to a security policy violation"
                : "Elevated helper process terminated before completing IPC authentication",
            exitCodeOpt.value_or(0u),
            "helper.client.early_exit_handshake",
        });
    }
    return Result<void>::err(std::move(err));
}

Result<std::string> PrivilegedActionClient::execute(
    PrivilegedCommand command,
    std::string_view paramsJson) {
    const std::string_view wireName = privilegedCommandWireName(command);
    if (wireName.empty()) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Invalid PrivilegedCommand value",
            0,
            "helper.client.invalid_command_enum",
        });
    }

    const std::string_view pView = paramsJson.empty() ? std::string_view("{}") : paramsJson;
    const json parsedParams = json::parse(pView.begin(), pView.end(), nullptr, false);
    if (parsedParams.is_discarded() || !parsedParams.is_object()) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "Privileged command parameters must be a valid JSON object",
            0,
            "helper.client.invalid_params_json",
        });
    }

    std::lock_guard<std::mutex> execLock(execMutex_);
    if (shutdownRequested_.load(std::memory_order_acquire)) {
        return Result<std::string>::err(Error{
            ErrorCode::Cancelled,
            "PrivilegedActionClient has been shut down",
            0,
            "helper.client.execute_after_shutdown",
        });
    }

    if (auto sessionRes = ensureAuthenticatedSessionLocked(); !sessionRes.hasValue()) {
        return Result<std::string>::err(std::move(sessionRes).error());
    }

    std::shared_ptr<lcc::IIpcChannel> ch;
    std::shared_ptr<IHelperProcessHandle> proc;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        ch = activeChannel_;
        proc = activeProcess_;
    }

    if (!ch || !proc) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "Helper IPC session is no longer active",
            0,
            "helper.client.session_lost",
        });
    }

    const json envelope = {
        {"command", std::string(wireName)},
        {"params", parsedParams},
    };
    const std::string payload = envelope.dump(-1, ' ', false, json::error_handler_t::replace);
    const auto reqTimeout = requestTimeoutForCommand(command);

    // Strictly single attempt — NEVER auto-retry mutating privileged commands.
    auto respRes = ch->sendRequest(payload, reqTimeout);
    if (respRes.hasValue()) {
        return respRes;
    }

    Error err = std::move(respRes).error();
    if (isSessionFatalError(err.code)) {
        const bool helperDied = !proc->isRunning()
            || (err.code == ErrorCode::IpcConnectionFailed
                && proc->waitForExit(std::chrono::milliseconds(50)));
        const auto exitCodeOpt = helperDied ? proc->exitCode() : std::nullopt;
        resetSessionLocked(false);

        if (helperDied && err.code == ErrorCode::IpcConnectionFailed) {
            if (auto log = Logger::get()) {
                log->error("Elevated helper terminated unexpectedly during command '{}' (exitCode={})",
                           wireName,
                           exitCodeOpt.value_or(0u));
            }
            return Result<std::string>::err(Error{
                ErrorCode::IpcConnectionFailed,
                "Elevated helper process terminated unexpectedly during operation",
                err.win32Error,
                "helper.client.helper_crashed",
            });
        }
        if (err.code == ErrorCode::Timeout) {
            return Result<std::string>::err(Error{
                ErrorCode::Timeout,
                "Elevated helper request timed out; outcome unknown (operation may still have completed in helper)",
                err.win32Error,
                "helper.client.request_timeout_outcome_unknown",
            });
        }
        if (err.code == ErrorCode::Cancelled) {
            return Result<std::string>::err(Error{
                ErrorCode::Cancelled,
                "Elevated helper request interrupted during shutdown; outcome unknown (operation may still have completed in helper)",
                err.win32Error,
                "helper.client.cancelled_outcome_unknown",
            });
        }
    }

    return Result<std::string>::err(std::move(err));
}

bool PrivilegedActionClient::isHelperActive() const {
    std::shared_ptr<lcc::IIpcChannel> ch;
    std::shared_ptr<IHelperProcessHandle> proc;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        ch = activeChannel_;
        proc = activeProcess_;
    }
    if (!ch || !proc || !proc->isRunning()) {
        return false;
    }
    auto* pipeClient = dynamic_cast<lcc::ipc::NamedPipeClient*>(ch.get());
    return pipeClient != nullptr && pipeClient->state() == lcc::ipc::ClientState::Authenticated;
}

uint32_t PrivilegedActionClient::activeHelperPid() const noexcept {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return activeProcess_ ? activeProcess_->pid() : 0u;
}

void PrivilegedActionClient::shutdown() {
    shutdownRequested_.store(true, std::memory_order_release);

    // Interrupt any in-flight connect() or sendRequest() immediately without waiting on execMutex_.
    std::shared_ptr<lcc::IIpcChannel> ch;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        ch = activeChannel_;
    }
    if (ch) {
        ch->close();
    }

    std::lock_guard<std::mutex> execLock(execMutex_);
    resetSessionLocked(true);
}

} // namespace lcc::helper
