#include "PowerShellJobRunner.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

class UniqueHandle final {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) noexcept : h_(h) {}
    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& other) noexcept : h_(std::exchange(other.h_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset();
            h_ = std::exchange(other.h_, nullptr);
        }
        return *this;
    }

    void reset(HANDLE h = nullptr) noexcept {
        if (h_ != nullptr && h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
        }
        h_ = h;
    }

    [[nodiscard]] HANDLE get() const noexcept { return h_; }
    [[nodiscard]] bool valid() const noexcept { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE* put() noexcept {
        reset();
        return &h_;
    }

private:
    HANDLE h_{nullptr};
};

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring stripExtendedPrefix(std::wstring p) {
    if (p.starts_with(L"\\\\?\\UNC\\")) {
        return L"\\\\" + p.substr(8u);
    }
    if (p.starts_with(L"\\\\?\\")) {
        return p.substr(4u);
    }
    return p;
}

bool canonicalizeTrustedFile(const std::wstring& candidate, std::wstring& canonicalOut) {
    const DWORD attrs = GetFileAttributesW(candidate.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    UniqueHandle h(CreateFileW(
        candidate.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!h.valid()) {
        return false;
    }
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetFinalPathNameByHandleW(h.get(), buf, static_cast<DWORD>(std::size(buf)), FILE_NAME_NORMALIZED);
    if (len == 0 || len >= std::size(buf)) {
        return false;
    }
    canonicalOut = stripExtendedPrefix(std::wstring(buf, len));
    return true;
}

bool validateWorkingDirectory(std::string_view dirUtf8, std::wstring& outWide) {
    if (dirUtf8.empty()) {
        outWide.clear();
        return true;
    }
    if (dirUtf8.find("..") != std::string_view::npos) {
        return false;
    }
    const std::wstring w = utf8ToWide(dirUtf8);
    if (w.empty()) {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(w.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
    }
    outWide = w;
    return true;
}

std::string base64EncodeBytes(const uint8_t* data, size_t len) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2u) / 3u) * 4u);
    for (size_t i = 0; i < len; i += 3u) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1u < len) ? data[i + 1u] : 0u;
        const uint32_t b2 = (i + 2u < len) ? data[i + 2u] : 0u;
        const uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
        out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
        out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
        out.push_back((i + 1u < len) ? kTable[(triple >> 6u) & 0x3Fu] : '=');
        out.push_back((i + 2u < len) ? kTable[triple & 0x3Fu] : '=');
    }
    return out;
}

void readPipeLoop(
    HANDLE readHandle,
    automation::ScriptOutputStream stream,
    std::string& bufferOut,
    std::atomic<bool>& truncatedFlag,
    std::mutex& callbackMutex,
    const automation::ScriptOutputCallback& callback) {
    char chunk[4096];
    DWORD bytesRead = 0;
    while (ReadFile(readHandle, chunk, static_cast<DWORD>(sizeof(chunk)), &bytesRead, nullptr) && bytesRead > 0) {
        const std::string_view sv(chunk, bytesRead);
        if (bufferOut.size() < PowerShellJobRunner::kMaxCapturedBytesPerStream) {
            const size_t space = PowerShellJobRunner::kMaxCapturedBytesPerStream - bufferOut.size();
            const size_t take = std::min(space, sv.size());
            bufferOut.append(sv.data(), take);
            if (take < sv.size()) {
                truncatedFlag.store(true, std::memory_order_release);
            }
        } else {
            truncatedFlag.store(true, std::memory_order_release);
        }
        if (callback) {
            std::lock_guard<std::mutex> lock(callbackMutex);
            callback(stream, sv);
        }
    }
}

} // namespace

Result<std::string> PowerShellJobRunner::resolvePowerShellExecutable(bool preferPwsh) {
    std::wstring resolved;

    if (preferPwsh) {
        wchar_t progFiles[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"ProgramFiles", progFiles, static_cast<DWORD>(std::size(progFiles))) > 0) {
            const std::wstring pwsh7 = std::wstring(progFiles) + L"\\PowerShell\\7\\pwsh.exe";
            if (canonicalizeTrustedFile(pwsh7, resolved)) {
                return Result<std::string>::ok(wideToUtf8(resolved));
            }
        }
    }

    wchar_t sysDir[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sysDir, static_cast<UINT>(std::size(sysDir)));
    if (n > 0 && n < std::size(sysDir)) {
        const std::wstring winPs = std::wstring(sysDir, n) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        if (canonicalizeTrustedFile(winPs, resolved)) {
            return Result<std::string>::ok(wideToUtf8(resolved));
        }
    }

    return Result<std::string>::err(Error{
        .code = ErrorCode::NotFound,
        .message = "Unable to locate trusted PowerShell executable.",
        .win32Error = GetLastError(),
        .context = "PowerShellJobRunner::resolvePowerShellExecutable",
    });
}

std::string PowerShellJobRunner::encodeUtf16LeBase64(std::string_view utf8Script) {
    const std::wstring wide = utf8ToWide(utf8Script);
    if (wide.empty()) {
        return {};
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(wide.data());
    return base64EncodeBytes(bytes, wide.size() * sizeof(wchar_t));
}

Result<automation::ScriptRunResult> PowerShellJobRunner::runScript(
    const automation::ScriptRunRequest& request,
    std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        automation::ScriptRunResult res;
        res.cancelled = true;
        return Result<automation::ScriptRunResult>::ok(std::move(res));
    }
    if (request.scriptContent.empty()) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "PowerShell script content must not be empty.",
            .win32Error = 0,
            .context = "PowerShellJobRunner::runScript",
        });
    }

    std::wstring workDirW;
    if (!validateWorkingDirectory(request.workingDirectory, workDirW)) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid or disallowed workingDirectory (missing, traversal, or reparse point).",
            .win32Error = 0,
            .context = "PowerShellJobRunner::runScript",
        });
    }

    auto exeRes = resolvePowerShellExecutable(request.preferPwsh);
    if (!exeRes) {
        return Result<automation::ScriptRunResult>::err(exeRes.error());
    }
    const std::wstring exePathW = utf8ToWide(exeRes.value());

    // Force UTF-8 encoding on stdout/stderr so streaming is deterministic across locales
    const std::string fullScript =
        "[Console]::InputEncoding = [System.Text.Encoding]::UTF8; "
        "[Console]::OutputEncoding = [System.Text.Encoding]::UTF8; "
        "$OutputEncoding = [System.Text.Encoding]::UTF8;\r\n" +
        request.scriptContent;
    const std::string encodedB64 = encodeUtf16LeBase64(fullScript);
    std::wstring cmdLine =
        L"\"" + exePathW + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " +
        utf8ToWide(encodedB64);

    // 1. Create Win32 Job Object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    UniqueHandle jobHandle(CreateJobObjectW(nullptr, nullptr));
    if (!jobHandle.valid()) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "CreateJobObjectW failed.",
            .win32Error = GetLastError(),
            .context = "PowerShellJobRunner::runScript",
        });
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobLimits{};
    jobLimits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(
            jobHandle.get(),
            JobObjectExtendedLimitInformation,
            &jobLimits,
            sizeof(jobLimits))) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "SetInformationJobObject(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) failed.",
            .win32Error = GetLastError(),
            .context = "PowerShellJobRunner::runScript",
        });
    }

    // 2. Create anonymous pipes for stdout and stderr (inherit ONLY child write handles)
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    UniqueHandle stdoutRead;
    UniqueHandle stdoutWrite;
    UniqueHandle stderrRead;
    UniqueHandle stderrWrite;
    if (!CreatePipe(stdoutRead.put(), stdoutWrite.put(), &sa, 0) ||
        !CreatePipe(stderrRead.put(), stderrWrite.put(), &sa, 0)) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "CreatePipe failed for PowerShell stdout/stderr.",
            .win32Error = GetLastError(),
            .context = "PowerShellJobRunner::runScript",
        });
    }
    (void)SetHandleInformation(stdoutRead.get(), HANDLE_FLAG_INHERIT, 0);
    (void)SetHandleInformation(stderrRead.get(), HANDLE_FLAG_INHERIT, 0);

    // 3. Spawn suspended process and bind to Job Object BEFORE ResumeThread (zero child escape race)
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = INVALID_HANDLE_VALUE;
    si.hStdOutput = stdoutWrite.get();
    si.hStdError = stderrWrite.get();

    PROCESS_INFORMATION pi{};
    const DWORD creationFlags = CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB;
    BOOL created = CreateProcessW(
        exePathW.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        TRUE,
        creationFlags,
        nullptr,
        workDirW.empty() ? nullptr : workDirW.c_str(),
        &si,
        &pi);
    if (!created) {
        // If parent job forbids CREATE_BREAKAWAY_FROM_JOB, retry without breakaway (Windows 8+ supports nested jobs)
        const DWORD fallbackFlags = CREATE_SUSPENDED | CREATE_NO_WINDOW;
        created = CreateProcessW(
            exePathW.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            TRUE,
            fallbackFlags,
            nullptr,
            workDirW.empty() ? nullptr : workDirW.c_str(),
            &si,
            &pi);
    }

    if (!created) {
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "CreateProcessW failed for PowerShell runner.",
            .win32Error = GetLastError(),
            .context = "PowerShellJobRunner::runScript",
        });
    }

    UniqueHandle procHandle(pi.hProcess);
    UniqueHandle threadHandle(pi.hThread);

    // Close parent's copies of child pipe write ends so EOF is delivered as soon as the job exits
    stdoutWrite.reset();
    stderrWrite.reset();

    if (!AssignProcessToJobObject(jobHandle.get(), procHandle.get())) {
        const DWORD err = GetLastError();
        (void)TerminateProcess(procHandle.get(), 1u);
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "AssignProcessToJobObject failed; aborted PowerShell launch.",
            .win32Error = err,
            .context = "PowerShellJobRunner::runScript",
        });
    }

    // Resume execution only after job assignment succeeded
    if (ResumeThread(threadHandle.get()) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        (void)TerminateJobObject(jobHandle.get(), 1u);
        return Result<automation::ScriptRunResult>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "ResumeThread failed for PowerShell process.",
            .win32Error = err,
            .context = "PowerShellJobRunner::runScript",
        });
    }
    threadHandle.reset();

    // 4. Stream stdout & stderr concurrently while enforcing timeout and stopToken
    automation::ScriptRunResult result;
    std::atomic<bool> truncated{false};
    std::mutex cbMutex;

    std::jthread stdoutReader([&]() {
        readPipeLoop(
            stdoutRead.get(),
            automation::ScriptOutputStream::Stdout,
            result.stdoutText,
            truncated,
            cbMutex,
            request.onOutput);
    });
    std::jthread stderrReader([&]() {
        readPipeLoop(
            stderrRead.get(),
            automation::ScriptOutputStream::Stderr,
            result.stderrText,
            truncated,
            cbMutex,
            request.onOutput);
    });

    const auto timeoutDur = std::chrono::milliseconds(std::clamp(request.timeoutMs, 100u, 300000u));
    const auto deadline = std::chrono::steady_clock::now() + timeoutDur;

    for (;;) {
        const DWORD waitRes = WaitForSingleObject(procHandle.get(), 25u);
        if (waitRes == WAIT_OBJECT_0) {
            break;
        }
        if (stopToken.stop_requested()) {
            result.cancelled = true;
            (void)TerminateJobObject(jobHandle.get(), 1u);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            result.timedOut = true;
            (void)TerminateJobObject(jobHandle.get(), 1u);
            break;
        }
    }

    // Ensure entire descendant tree is killed when job closes (also guarantees pipe write handles close)
    if (result.cancelled || result.timedOut) {
        (void)WaitForSingleObject(procHandle.get(), 3000u);
    }
    jobHandle.reset();

    stdoutReader.join();
    stderrReader.join();

    DWORD exitCode = 1u;
    if (GetExitCodeProcess(procHandle.get(), &exitCode)) {
        result.exitCode = static_cast<int32_t>(exitCode);
    }
    result.outputTruncated = truncated.load(std::memory_order_acquire);

    return Result<automation::ScriptRunResult>::ok(std::move(result));
}

} // namespace lcc::platform::win32
