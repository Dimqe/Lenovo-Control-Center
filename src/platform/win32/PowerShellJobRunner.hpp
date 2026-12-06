#pragma once

#include "AutomationInterfaces.hpp"

#include <cstddef>
#include <string>

namespace lcc::platform::win32 {

/// Layer 4 Win32 Job Object PowerShell runner (SECURITY.md §5, ARCHITECTURE.md §5, TASKS.md LCC-023).
///
/// Security & process-tree guarantees:
/// - Resolves trusted PowerShell binary (`pwsh.exe` in Program Files or `%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe`)
///   with canonical path verification (`GetFinalPathNameByHandleW`).
/// - Always launches with `-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand <UTF-16LE Base64>`
///   (zero command-line quoting/injection risk; forces UTF-8 stdout/stderr encoding).
/// - Creates a Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`), creates process with `CREATE_SUSPENDED`,
///   assigns to job BEFORE `ResumeThread` (zero escape race for child processes).
/// - Streams UTF-8 stdout & stderr concurrently via anonymous pipes with bounded memory cap (1 MiB/stream).
/// - On `timeoutMs` expiration OR `stopToken` cancellation, invokes `TerminateJobObject(job, 1)` immediately,
///   killing the entire descendant process tree.
class PowerShellJobRunner final : public automation::IScriptJobRunner {
public:
    static constexpr size_t kMaxCapturedBytesPerStream = 1048576u; // 1 MiB guard

    PowerShellJobRunner() = default;
    ~PowerShellJobRunner() override = default;

    [[nodiscard]] Result<automation::ScriptRunResult> runScript(
        const automation::ScriptRunRequest& request,
        std::stop_token stopToken) override;

    /// Pure helper exposed for unit/integration tests: resolves trusted PowerShell executable path.
    [[nodiscard]] static Result<std::string> resolvePowerShellExecutable(bool preferPwsh);

    /// Pure helper exposed for tests: encodes UTF-8 script into UTF-16LE Base64 for `-EncodedCommand`.
    [[nodiscard]] static std::string encodeUtf16LeBase64(std::string_view utf8Script);
};

} // namespace lcc::platform::win32
