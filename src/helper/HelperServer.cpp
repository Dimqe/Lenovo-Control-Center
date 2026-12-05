#include "HelperServer.hpp"

#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/PipeDacl.hpp"
#include "lcc/services/Logger.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <utility>
#include <vector>

namespace lcc::helper {

namespace {

constexpr std::string_view kPipeIdFlagPrefix = "--pipe-id=";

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
            "helper.wide_to_utf8",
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
            "helper.wide_to_utf8_write",
        });
    }
    return Result<std::string>::ok(std::move(out));
}

Result<std::string> resolveSiblingUiCanonicalPath() {
    std::wstring modulePath(MAX_PATH, L'\0');
    DWORD len = 0;
    while (true) {
        len = GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        if (len == 0) {
            return Result<std::string>::err(Error{
                ErrorCode::SystemApiFailed,
                "GetModuleFileNameW failed for legion-helper.exe",
                static_cast<uint32_t>(GetLastError()),
                "helper.resolve_ui_path.module_name",
            });
        }
        if (len < modulePath.size() - 1) {
            modulePath.resize(len);
            break;
        }
        if (modulePath.size() >= 32768u) {
            return Result<std::string>::err(Error{
                ErrorCode::SystemApiFailed,
                "Helper executable path exceeds maximum supported length",
                0,
                "helper.resolve_ui_path.too_long",
            });
        }
        modulePath.resize(modulePath.size() * 2u);
    }

    // Resolve canonical on-disk path via GetFinalPathNameByHandleW to eliminate symlinks/8.3 aliases.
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
            "Failed to open helper executable for canonical path resolution",
            static_cast<uint32_t>(GetLastError()),
            "helper.resolve_ui_path.open_self",
        });
    }
    UniqueWinHandle selfFile(rawFile);

    const DWORD needed = GetFinalPathNameByHandleW(selfFile.handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "GetFinalPathNameByHandleW failed for helper executable",
            static_cast<uint32_t>(GetLastError()),
            "helper.resolve_ui_path.final_path_len",
        });
    }
    std::wstring finalPathW(static_cast<size_t>(needed), L'\0');
    const DWORD written = GetFinalPathNameByHandleW(
        selfFile.handle, finalPathW.data(), needed, FILE_NAME_NORMALIZED);
    if (written == 0 || written >= needed) {
        return Result<std::string>::err(Error{
            ErrorCode::SystemApiFailed,
            "GetFinalPathNameByHandleW failed reading helper canonical path",
            static_cast<uint32_t>(GetLastError()),
            "helper.resolve_ui_path.final_path",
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

    std::filesystem::path helperDir = std::filesystem::path(normSelfRes.value()).parent_path();
    std::filesystem::path uiPath = helperDir / "legion-ui.exe";
    return lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(uiPath.string());
}

uint32_t computeIdleTimeoutSecondsCeil(std::chrono::milliseconds idleTimeout) noexcept {
    if (idleTimeout.count() <= 0) {
        return 1u;
    }
    const int64_t secs = (idleTimeout.count() + 999) / 1000;
    constexpr int64_t kMaxSecs = 3600;
    return static_cast<uint32_t>(std::clamp<int64_t>(secs, 1, kMaxSecs));
}

} // namespace

Result<HelperCliOptions> parseHelperCommandLine(std::span<const std::string_view> args) {
    // Strictly require exact shape: [program, "--pipe-id=<lowercase-uuid>"]
    if (args.size() < 2u) {
        return Result<HelperCliOptions>::err(Error{
            ErrorCode::InvalidArgument,
            "Missing required --pipe-id=<uuid> argument",
            0,
            "helper.cli.missing_pipe_id",
        });
    }
    if (args.size() > 2u) {
        return Result<HelperCliOptions>::err(Error{
            ErrorCode::InvalidArgument,
            "Unexpected or duplicate command-line arguments; only --pipe-id=<uuid> is accepted",
            0,
            "helper.cli.extra_arguments",
        });
    }

    const std::string_view arg = args[1];
    if (!arg.starts_with(kPipeIdFlagPrefix)) {
        return Result<HelperCliOptions>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid argument format; expected --pipe-id=<uuid>",
            0,
            "helper.cli.invalid_flag",
        });
    }

    const std::string_view pipeId = arg.substr(kPipeIdFlagPrefix.size());
    if (!lcc::ipc::isValidPipeId(pipeId)) {
        return Result<HelperCliOptions>::err(Error{
            ErrorCode::InvalidArgument,
            "Malformed --pipe-id value; expected canonical lowercase RFC 4122 UUID",
            0,
            "helper.cli.invalid_pipe_id",
        });
    }

    HelperCliOptions options;
    options.pipeId = std::string(pipeId);
    return Result<HelperCliOptions>::ok(std::move(options));
}

Result<HelperServerConfig> HelperServer::createProductionConfig(std::string pipeId) {
    if (!lcc::ipc::isValidPipeId(pipeId)) {
        return Result<HelperServerConfig>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid pipeId for HelperServer production configuration",
            0,
            "helper.config.invalid_pipe_id",
        });
    }

    DWORD sessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId)) {
        return Result<HelperServerConfig>::err(Error{
            ErrorCode::SystemApiFailed,
            "ProcessIdToSessionId failed for legion-helper.exe",
            static_cast<uint32_t>(GetLastError()),
            "helper.config.session_id",
        });
    }

    auto userSidRes = lcc::ipc::PipeDacl::currentProcessUserSid();
    if (!userSidRes.hasValue()) {
        return Result<HelperServerConfig>::err(std::move(userSidRes).error());
    }

    auto uiPathRes = resolveSiblingUiCanonicalPath();
    if (!uiPathRes.hasValue()) {
        return Result<HelperServerConfig>::err(std::move(uiPathRes).error());
    }

    HelperServerConfig config;
    config.sessionId = static_cast<uint32_t>(sessionId);
    config.pipeId = std::move(pipeId);
    config.allowedUserSid = std::move(userSidRes).value();
    config.expectedUiExecutablePath = std::move(uiPathRes).value();
    config.pinnedCertSha256 = lcc::ipc::MutualSecurityVerifier::configuredReleaseCertPin();
    // Compile-time enforced: always false in Release builds; enabled only in Debug with LCC_ALLOW_UNSIGNED_IPC_DEV=ON.
    config.allowUnsignedDev = lcc::ipc::MutualSecurityVerifier::isUnsignedDevAllowedInBuild();
    config.connectTimeout = HelperServerConfig::kDefaultConnectTimeout;
    config.handshakeTimeout = HelperServerConfig::kDefaultHandshakeTimeout;
    config.idleTimeout = HelperServerConfig::kDefaultIdleTimeout;
    return Result<HelperServerConfig>::ok(std::move(config));
}

lcc::ipc::PeerVerificationPolicy HelperServer::buildUiClientPolicy(
    const HelperServerConfig& config) {
    lcc::ipc::PeerVerificationPolicy policy;
    policy.expectedRole = lcc::ipc::PeerRole::UiClient;
    policy.requireElevated = false; // legion-ui.exe MUST remain asInvoker (non-elevated)
    policy.expectedSessionId = config.sessionId;
    policy.expectedUserSid = config.allowedUserSid;
    policy.expectedCanonicalPath = config.expectedUiExecutablePath;
    policy.pinnedCertSha256 = config.pinnedCertSha256;
    policy.allowUnsignedDev =
        config.allowUnsignedDev && lcc::ipc::MutualSecurityVerifier::isUnsignedDevAllowedInBuild();
    return policy;
}

HelperServer::HelperServer(HelperServerConfig config)
    : config_(std::move(config)) {}

HelperServer::~HelperServer() {
    shutdown();
}

Result<void> HelperServer::registerHandler(std::shared_ptr<IHelperCommandHandler> handler) {
    if (!handler) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Helper command handler cannot be null",
            0,
            "helper.register.null_handler",
        });
    }

    const PrivilegedCommand command = handler->supportedCommand();
    if (privilegedCommandWireName(command).empty()) {
        return Result<void>::err(Error{
            ErrorCode::IpcUnauthorizedCommand,
            "Helper command handler targets an unknown PrivilegedCommand",
            0,
            "helper.register.unknown_command",
        });
    }

    std::lock_guard<std::mutex> lock(handlersMutex_);
    auto [it, inserted] = handlers_.emplace(command, std::move(handler));
    if (!inserted) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Duplicate helper command handler registration",
            0,
            "helper.register.duplicate",
        });
    }
    return Result<void>::ok();
}

bool HelperServer::hasHandler(PrivilegedCommand command) const {
    std::lock_guard<std::mutex> lock(handlersMutex_);
    return handlers_.contains(command);
}

Result<std::string> HelperServer::dispatchValidatedCommand(
    const lcc::ipc::ValidatedCommand& command) {
    // Snapshot handler under lock, then execute strictly outside all internal locks.
    std::shared_ptr<IHelperCommandHandler> handler;
    {
        std::lock_guard<std::mutex> lock(handlersMutex_);
        const auto it = handlers_.find(command.command);
        if (it != handlers_.end()) {
            handler = it->second;
        }
    }

    if (!handler) {
        if (auto log = Logger::get()) {
            log->warn(
                "Helper rejected allowlisted command '{}': no OS handler registered in this build",
                command.wireName);
        }
        return Result<std::string>::err(Error{
            ErrorCode::NotFound,
            "Privileged command handler is not registered in this build",
            0,
            "helper.dispatch.handler_not_registered",
        });
    }

    try {
        auto result = handler->execute(command);
        if (!result.hasValue()) {
            if (auto log = Logger::get()) {
                log->warn(
                    "Helper command '{}' failed with errorCode={} win32={}",
                    command.wireName,
                    static_cast<int32_t>(result.error().code),
                    result.error().win32Error);
            }
        }
        return result;
    } catch (const std::exception&) {
        if (auto log = Logger::get()) {
            log->error("Helper command '{}' threw an unhandled std::exception", command.wireName);
        }
        return Result<std::string>::err(Error{
            ErrorCode::InternalError,
            "Internal error executing privileged command",
            0,
            "helper.dispatch.std_exception",
        });
    } catch (...) {
        if (auto log = Logger::get()) {
            log->error("Helper command '{}' threw an unknown exception", command.wireName);
        }
        return Result<std::string>::err(Error{
            ErrorCode::InternalError,
            "Internal error executing privileged command",
            0,
            "helper.dispatch.unknown_exception",
        });
    }
}

HelperRunResult HelperServer::run() {
    HelperRunResult result;

    bool expectedRunning = false;
    if (!running_.compare_exchange_strong(expectedRunning, true, std::memory_order_acq_rel)) {
        result.exitCode = HelperExitCode::InternalError;
        result.stopReason = HelperStopReason::InvalidConfig;
        result.lastError = Error{
            ErrorCode::AlreadyRunning,
            "HelperServer::run() is already active",
            0,
            "helper.run.already_running",
        };
        return result;
    }

    struct RunningScopeGuard {
        HelperServer& self;
        ~RunningScopeGuard() {
            std::shared_ptr<lcc::ipc::NamedPipeServer> srv;
            {
                std::lock_guard<std::mutex> lock(self.serverMutex_);
                srv = std::move(self.activeServer_);
            }
            if (srv) {
                srv->stop();
            }
            self.running_.store(false, std::memory_order_release);
        }
    } runningGuard{*this};

    // 1. Validate configuration fail-closed before creating any Win32 Named Pipe.
    if (!lcc::ipc::isValidPipeId(config_.pipeId)
        || config_.allowedUserSid.empty()
        || config_.expectedUiExecutablePath.empty()
        || config_.connectTimeout.count() <= 0
        || config_.handshakeTimeout.count() <= 0
        || config_.idleTimeout.count() <= 0) {
        result.exitCode = HelperExitCode::InitializationFailed;
        result.stopReason = HelperStopReason::InvalidConfig;
        result.lastError = Error{
            ErrorCode::InvalidArgument,
            "HelperServer configuration is incomplete or invalid",
            0,
            "helper.run.invalid_config",
        };
        return result;
    }

    auto normUiPathRes = lcc::ipc::MutualSecurityVerifier::normalizeCanonicalPath(
        config_.expectedUiExecutablePath);
    if (!normUiPathRes.hasValue()) {
        result.exitCode = HelperExitCode::InitializationFailed;
        result.stopReason = HelperStopReason::InvalidConfig;
        result.lastError = std::move(normUiPathRes).error();
        return result;
    }

    if (shutdownRequested_.load(std::memory_order_acquire)) {
        result.exitCode = HelperExitCode::Ok;
        result.stopReason = HelperStopReason::ShutdownRequested;
        return result;
    }

    // 2. Construct and bind the exclusive LCC-006 NamedPipeServer.
    lcc::ipc::NamedPipeServerConfig pipeConfig;
    pipeConfig.sessionId = config_.sessionId;
    pipeConfig.pipeId = config_.pipeId;
    pipeConfig.allowedUserSid = config_.allowedUserSid;
    pipeConfig.clientPolicy = buildUiClientPolicy(config_);
    pipeConfig.clientPolicy.expectedCanonicalPath = std::move(normUiPathRes).value();
    pipeConfig.idleTimeoutSeconds = computeIdleTimeoutSecondsCeil(config_.idleTimeout);
    pipeConfig.identityInspector = config_.identityInspector;

    auto server = std::make_shared<lcc::ipc::NamedPipeServer>(std::move(pipeConfig));
    {
        std::lock_guard<std::mutex> lock(serverMutex_);
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            result.exitCode = HelperExitCode::Ok;
            result.stopReason = HelperStopReason::ShutdownRequested;
            return result;
        }
        activeServer_ = server;
    }

    auto listenRes = server->listen();
    if (!listenRes.hasValue()) {
        result.exitCode = HelperExitCode::PipeCreateFailed;
        result.stopReason = HelperStopReason::PipeCreateFailed;
        result.lastError = std::move(listenRes).error();
        if (auto log = Logger::get()) {
            log->error("Helper failed to create exclusive Named Pipe (errorCode={} win32={})",
                       static_cast<int32_t>(result.lastError.code),
                       result.lastError.win32Error);
        }
        return result;
    }

    if (config_.onListening) {
        config_.onListening(server->pipeName());
    }

    // 3. Wait for one UI connection, verify peer identity fail-closed, and complete handshake.
    auto acceptRes = server->acceptAndAuthenticate(config_.connectTimeout, config_.handshakeTimeout);
    if (!acceptRes.hasValue()) {
        result.lastError = std::move(acceptRes).error();
        if (shutdownRequested_.load(std::memory_order_acquire)
            || result.lastError.code == ErrorCode::Cancelled) {
            result.exitCode = HelperExitCode::Ok;
            result.stopReason = HelperStopReason::ShutdownRequested;
        } else if (result.lastError.code == ErrorCode::Timeout) {
            result.exitCode = HelperExitCode::ConnectTimeout;
            result.stopReason = HelperStopReason::ConnectTimeout;
        } else if (result.lastError.code == ErrorCode::IpcSecurityViolation
                   || result.lastError.code == ErrorCode::AccessDenied) {
            result.exitCode = HelperExitCode::SecurityViolation;
            result.stopReason = HelperStopReason::SecurityViolation;
        } else if (result.lastError.code == ErrorCode::IpcConnectionFailed) {
            result.exitCode = HelperExitCode::Ok;
            result.stopReason = HelperStopReason::ClientDisconnected;
        } else {
            result.exitCode = HelperExitCode::InternalError;
            result.stopReason = HelperStopReason::InternalError;
        }
        if (auto log = Logger::get()) {
            log->warn("Helper accept/authenticate ended with stopReason={} errorCode={}",
                      static_cast<int>(result.stopReason),
                      static_cast<int32_t>(result.lastError.code));
        }
        return result;
    }

    if (auto log = Logger::get()) {
        log->info("Helper authenticated UI peer pid={} session={}",
                  acceptRes.value().pid,
                  acceptRes.value().sessionId);
    }

    // 4. Serve authenticated requests under a strict monotonic idle timeout.
    //    Only valid, authenticated, allowlisted requests that complete dispatch reset the clock.
    auto lastValidActivity = std::chrono::steady_clock::now();

    while (!shutdownRequested_.load(std::memory_order_acquire)
           && server->state() == lcc::ipc::ServerState::Authenticated) {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastValidActivity);
        if (elapsed >= config_.idleTimeout) {
            result.exitCode = HelperExitCode::Ok;
            result.stopReason = HelperStopReason::IdleTimeout;
            result.processedRequests = processedRequests_.load(std::memory_order_acquire);
            if (auto log = Logger::get()) {
                log->info("Helper exiting cleanly after idle timeout (processed={})",
                          result.processedRequests);
            }
            return result;
        }

        const auto remainingIdle = config_.idleTimeout - elapsed;
        bool validCommandDispatched = false;

        auto serveRes = server->serveOneRequest(
            [&](const lcc::ipc::ValidatedCommand& cmd) -> Result<std::string> {
                validCommandDispatched = true;
                return dispatchValidatedCommand(cmd);
            },
            remainingIdle);

        if (!serveRes.hasValue()) {
            result.lastError = std::move(serveRes).error();
            result.processedRequests = processedRequests_.load(std::memory_order_acquire);

            if (shutdownRequested_.load(std::memory_order_acquire)
                || result.lastError.code == ErrorCode::Cancelled) {
                result.exitCode = HelperExitCode::Ok;
                result.stopReason = HelperStopReason::ShutdownRequested;
            } else if (result.lastError.code == ErrorCode::Timeout) {
                result.exitCode = HelperExitCode::Ok;
                result.stopReason = HelperStopReason::IdleTimeout;
            } else if (result.lastError.code == ErrorCode::IpcConnectionFailed) {
                result.exitCode = HelperExitCode::Ok;
                result.stopReason = HelperStopReason::ClientDisconnected;
            } else if (result.lastError.code == ErrorCode::IpcSecurityViolation) {
                result.exitCode = HelperExitCode::SecurityViolation;
                result.stopReason = HelperStopReason::SecurityViolation;
            } else {
                result.exitCode = HelperExitCode::InternalError;
                result.stopReason = HelperStopReason::InternalError;
            }
            if (auto log = Logger::get()) {
                log->info("Helper session ended stopReason={} errorCode={} processed={}",
                          static_cast<int>(result.stopReason),
                          static_cast<int32_t>(result.lastError.code),
                          result.processedRequests);
            }
            return result;
        }

        // Reset monotonic idle deadline ONLY when an authenticated, allowlisted request was processed.
        // Rejected unknown commands or invalid-parameter requests do NOT extend helper lifetime.
        if (validCommandDispatched) {
            processedRequests_.fetch_add(1u, std::memory_order_acq_rel);
            lastValidActivity = std::chrono::steady_clock::now();
        }
    }

    result.processedRequests = processedRequests_.load(std::memory_order_acquire);
    result.exitCode = HelperExitCode::Ok;
    result.stopReason = shutdownRequested_.load(std::memory_order_acquire)
        ? HelperStopReason::ShutdownRequested
        : HelperStopReason::ClientDisconnected;
    return result;
}

void HelperServer::shutdown() {
    shutdownRequested_.store(true, std::memory_order_release);
    std::shared_ptr<lcc::ipc::NamedPipeServer> srv;
    {
        std::lock_guard<std::mutex> lock(serverMutex_);
        srv = activeServer_;
    }
    if (srv) {
        srv->stop();
    }
}

bool HelperServer::isRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

uint64_t HelperServer::processedRequestCount() const noexcept {
    return processedRequests_.load(std::memory_order_acquire);
}

} // namespace lcc::helper
