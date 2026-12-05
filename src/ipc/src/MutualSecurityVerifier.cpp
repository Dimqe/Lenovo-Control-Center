#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/ipc/IpcSessionState.hpp"

#include <windows.h>
#include <sddl.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

#if defined(NDEBUG) && defined(LCC_ALLOW_UNSIGNED_IPC_DEV) && (LCC_ALLOW_UNSIGNED_IPC_DEV != 0)
#error "LCC_ALLOW_UNSIGNED_IPC_DEV must never be enabled in Release (NDEBUG) builds."
#endif

namespace lcc::ipc {

namespace {

struct UniqueHandle {
    HANDLE handle{nullptr};

    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) noexcept : handle(h) {}
    ~UniqueHandle() {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
};

struct LocalFreeDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr != nullptr) {
            LocalFree(ptr);
        }
    }
};

using LocalUniquePtr = std::unique_ptr<void, LocalFreeDeleter>;

Error makeSecError(ErrorCode code, std::string message, DWORD win32Err, std::string context) {
    return Error{code, std::move(message), static_cast<uint32_t>(win32Err), std::move(context)};
}

std::string encodeLowerHex(const uint8_t* bytes, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(bytes[i] >> 4u) & 0x0Fu]);
        out.push_back(kHex[bytes[i] & 0x0Fu]);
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
        return Result<std::wstring>::err(makeSecError(
            ErrorCode::InvalidArgument,
            "Invalid UTF-8 path string",
            GetLastError(),
            "ipc.verify.utf8_to_wide"));
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        out.data(), needed);
    if (written != needed) {
        return Result<std::wstring>::err(makeSecError(
            ErrorCode::SystemApiFailed,
            "UTF-8 to UTF-16 conversion failed",
            GetLastError(),
            "ipc.verify.utf8_to_wide_write"));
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
        return Result<std::string>::err(makeSecError(
            ErrorCode::SystemApiFailed,
            "UTF-16 to UTF-8 conversion failed",
            GetLastError(),
            "ipc.verify.wide_to_utf8"));
    }
    std::string out(static_cast<size_t>(needed), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), static_cast<int>(wide.size()),
        out.data(), needed, nullptr, nullptr);
    if (written != needed) {
        return Result<std::string>::err(makeSecError(
            ErrorCode::SystemApiFailed,
            "UTF-16 to UTF-8 write failed",
            GetLastError(),
            "ipc.verify.wide_to_utf8_write"));
    }
    return Result<std::string>::ok(std::move(out));
}

uint64_t fileTimeToUint64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32u) | static_cast<uint64_t>(ft.dwLowDateTime);
}

Result<std::wstring> queryFinalPathByHandle(HANDLE hFile) {
    const DWORD needed = GetFinalPathNameByHandleW(
        hFile, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0) {
        return Result<std::wstring>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "GetFinalPathNameByHandleW size query failed",
            GetLastError(),
            "ipc.verify.final_path_size"));
    }

    std::wstring buf(static_cast<size_t>(needed), L'\0');
    const DWORD written = GetFinalPathNameByHandleW(
        hFile, buf.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written >= needed) {
        return Result<std::wstring>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "GetFinalPathNameByHandleW failed",
            GetLastError(),
            "ipc.verify.final_path"));
    }
    buf.resize(static_cast<size_t>(written));
    return Result<std::wstring>::ok(std::move(buf));
}

struct AuthenticodeResult {
    bool valid{false};
    std::string leafCertSha256;
    uint32_t win32Status{0};
};

/// Verifies Authenticode signature directly against an already-open file handle (`hFile`)
/// to prevent TOCTOU file replacement between canonical path resolution and verification.
AuthenticodeResult verifyAuthenticodeOnHandle(HANDLE hFile, const std::wstring& canonicalPathW) {
    AuthenticodeResult out{};

    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(WINTRUST_FILE_INFO);
    fileInfo.pcwszFilePath = canonicalPathW.c_str();
    fileInfo.hFile = hFile;
    fileInfo.pgKnownSubject = nullptr;

    WINTRUST_DATA wtd{};
    wtd.cbStruct = sizeof(WINTRUST_DATA);
    wtd.dwUIChoice = WTD_UI_NONE;
    wtd.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    wtd.dwUnionChoice = WTD_CHOICE_FILE;
    wtd.pFile = &fileInfo;
    wtd.dwStateAction = WTD_STATEACTION_VERIFY;
    // Offline-safe revocation check: uses Windows cache without blocking local-first apps on network.
    wtd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_CHAIN;

    GUID actionGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &wtd);
    out.win32Status = static_cast<uint32_t>(status);

    if (status == ERROR_SUCCESS && wtd.hWVTStateData != nullptr) {
        CRYPT_PROVIDER_DATA* provData = WTHelperProvDataFromStateData(wtd.hWVTStateData);
        if (provData != nullptr) {
            CRYPT_PROVIDER_SGNR* signer = WTHelperGetProvSignerFromChain(provData, 0, FALSE, 0);
            if (signer != nullptr) {
                CRYPT_PROVIDER_CERT* leafCert = WTHelperGetProvCertFromChain(signer, 0);
                if (leafCert != nullptr && leafCert->pCert != nullptr) {
                    std::array<uint8_t, 32> sha256{};
                    DWORD hashSize = static_cast<DWORD>(sha256.size());
                    if (CertGetCertificateContextProperty(
                            leafCert->pCert,
                            CERT_SHA256_HASH_PROP_ID,
                            sha256.data(),
                            &hashSize)
                        && hashSize == sha256.size()) {
                        out.leafCertSha256 = encodeLowerHex(sha256.data(), sha256.size());
                        out.valid = true;
                    }
                }
            }
        }
    }

    // Always close WinVerifyTrust state data to prevent resource leaks.
    wtd.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &actionGuid, &wtd);

    return out;
}

Result<std::wstring> queryProcessImagePath(HANDLE hProcess) {
    DWORD capacity = 512;
    for (int attempt = 0; attempt < 5; ++attempt) {
        std::wstring buf(capacity, L'\0');
        DWORD len = capacity;
        if (QueryFullProcessImageNameW(hProcess, 0, buf.data(), &len)) {
            buf.resize(len);
            return Result<std::wstring>::ok(std::move(buf));
        }
        const DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER) {
            return Result<std::wstring>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "QueryFullProcessImageNameW failed",
                err,
                "ipc.verify.query_image_name"));
        }
        capacity *= 2;
    }
    return Result<std::wstring>::err(makeSecError(
        ErrorCode::IpcSecurityViolation,
        "Process executable path exceeded maximum buffer size",
        ERROR_INSUFFICIENT_BUFFER,
        "ipc.verify.image_path_too_long"));
}

class Win32ProcessIdentityInspector final : public IProcessIdentityInspector {
public:
    Result<ProcessIdentitySnapshot> inspectProcess(uint32_t pid) const override {
        if (pid == 0) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer PID must be non-zero",
                ERROR_INVALID_PARAMETER,
                "ipc.verify.zero_pid"));
        }

        HANDLE rawProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        if (rawProc == nullptr) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Failed to open peer process handle for security verification",
                GetLastError(),
                "ipc.verify.open_process"));
        }
        UniqueHandle proc(rawProc);

        // Confirm process is still alive before inspecting attributes.
        if (WaitForSingleObject(proc.handle, 0) != WAIT_TIMEOUT) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer process already exited during identity verification",
                0,
                "ipc.verify.process_exited_before"));
        }

        FILETIME creationBefore{};
        FILETIME exitTime{};
        FILETIME kernelTime{};
        FILETIME userTime{};
        if (!GetProcessTimes(proc.handle, &creationBefore, &exitTime, &kernelTime, &userTime)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "GetProcessTimes failed for peer process",
                GetLastError(),
                "ipc.verify.process_times"));
        }
        const uint64_t creationFt = fileTimeToUint64(creationBefore);
        if (creationFt == 0) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer process creation time is zero",
                0,
                "ipc.verify.zero_creation_time"));
        }

        DWORD pidSessionId = 0;
        if (!ProcessIdToSessionId(pid, &pidSessionId)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "ProcessIdToSessionId failed for peer process",
                GetLastError(),
                "ipc.verify.pid_to_session"));
        }

        HANDLE rawToken = nullptr;
        if (!OpenProcessToken(proc.handle, TOKEN_QUERY, &rawToken)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "OpenProcessToken failed for peer process",
                GetLastError(),
                "ipc.verify.open_token"));
        }
        UniqueHandle token(rawToken);

        // Cross-check token session ID against ProcessIdToSessionId.
        DWORD tokenSessionId = 0;
        DWORD sessionInfoLen = sizeof(tokenSessionId);
        if (!GetTokenInformation(token.handle, TokenSessionId, &tokenSessionId, sizeof(tokenSessionId), &sessionInfoLen)
            || tokenSessionId != pidSessionId) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer token Session ID mismatch or query failed",
                GetLastError(),
                "ipc.verify.token_session"));
        }

        // Query TokenUser SID.
        DWORD userBufLen = 0;
        (void)GetTokenInformation(token.handle, TokenUser, nullptr, 0, &userBufLen);
        if (userBufLen == 0) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "GetTokenInformation(TokenUser) size query failed",
                GetLastError(),
                "ipc.verify.token_user_size"));
        }
        std::vector<uint8_t> userBuf(userBufLen);
        if (!GetTokenInformation(token.handle, TokenUser, userBuf.data(), userBufLen, &userBufLen)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "GetTokenInformation(TokenUser) failed",
                GetLastError(),
                "ipc.verify.token_user"));
        }
        const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(userBuf.data());
        LPWSTR rawSidStr = nullptr;
        if (!ConvertSidToStringSidW(tokenUser->User.Sid, &rawSidStr) || rawSidStr == nullptr) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "ConvertSidToStringSidW failed for peer process",
                GetLastError(),
                "ipc.verify.sid_to_string"));
        }
        LocalUniquePtr sidStrGuard(rawSidStr);
        auto sidUtf8Res = wideToUtf8(rawSidStr);
        if (!sidUtf8Res.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(sidUtf8Res.error());
        }

        // Query TokenElevation.
        TOKEN_ELEVATION elevation{};
        DWORD elevLen = sizeof(elevation);
        if (!GetTokenInformation(token.handle, TokenElevation, &elevation, sizeof(elevation), &elevLen)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "GetTokenInformation(TokenElevation) failed",
                GetLastError(),
                "ipc.verify.token_elevation"));
        }

        // Resolve executable image path from the open process handle, then open the image file itself
        // so canonical path resolution and WinVerifyTrust operate on the exact same file handle.
        auto imagePathRes = queryProcessImagePath(proc.handle);
        if (!imagePathRes.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(imagePathRes.error());
        }

        HANDLE rawFile = CreateFileW(
            imagePathRes.value().c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (rawFile == INVALID_HANDLE_VALUE) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Failed to open peer executable image for verification",
                GetLastError(),
                "ipc.verify.open_image"));
        }
        UniqueHandle imageFile(rawFile);

        auto finalPathWRes = queryFinalPathByHandle(imageFile.handle);
        if (!finalPathWRes.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(finalPathWRes.error());
        }
        auto finalPathUtf8Res = wideToUtf8(finalPathWRes.value());
        if (!finalPathUtf8Res.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(finalPathUtf8Res.error());
        }
        auto normPathRes = MutualSecurityVerifier::normalizeCanonicalPath(finalPathUtf8Res.value());
        if (!normPathRes.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(normPathRes.error());
        }

        const AuthenticodeResult sig = verifyAuthenticodeOnHandle(imageFile.handle, finalPathWRes.value());

        // Post-inspection liveness & PID-reuse check on the same process handle.
        FILETIME creationAfter{};
        if (WaitForSingleObject(proc.handle, 0) != WAIT_TIMEOUT
            || !GetProcessTimes(proc.handle, &creationAfter, &exitTime, &kernelTime, &userTime)
            || fileTimeToUint64(creationAfter) != creationFt) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer process terminated or changed identity during verification",
                0,
                "ipc.verify.process_changed"));
        }

        ProcessIdentitySnapshot snapshot;
        snapshot.pid = pid;
        snapshot.creationTimeFileTime = creationFt;
        snapshot.sessionId = static_cast<uint32_t>(tokenSessionId);
        snapshot.userSid = std::move(sidUtf8Res.value());
        snapshot.isElevated = (elevation.TokenIsElevated != 0);
        snapshot.canonicalExecutablePath = std::move(normPathRes.value());
        snapshot.authenticodeValid = sig.valid;
        snapshot.leafCertSha256 = sig.leafCertSha256;
        return Result<ProcessIdentitySnapshot>::ok(std::move(snapshot));
    }
};

} // namespace

MutualSecurityVerifier::MutualSecurityVerifier(
    std::shared_ptr<const IProcessIdentityInspector> inspector)
    : inspector_(inspector ? std::move(inspector) : createWin32Inspector()) {}

std::shared_ptr<const IProcessIdentityInspector> MutualSecurityVerifier::createWin32Inspector() {
    return std::make_shared<Win32ProcessIdentityInspector>();
}

std::string MutualSecurityVerifier::configuredReleaseCertPin() {
#ifdef LCC_RELEASE_CERT_SHA256
    return std::string(LCC_RELEASE_CERT_SHA256);
#else
    return {};
#endif
}

Result<std::string> MutualSecurityVerifier::normalizeSha256Thumbprint(std::string_view pin) {
    if (pin.size() != 64) {
        return Result<std::string>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Certificate SHA-256 thumbprint pin must be exactly 64 hex characters",
            0,
            "ipc.verify.pin_length"));
    }

    std::string normalized;
    normalized.reserve(64);
    for (unsigned char c : pin) {
        if (c >= '0' && c <= '9') {
            normalized.push_back(static_cast<char>(c));
        } else if (c >= 'a' && c <= 'f') {
            normalized.push_back(static_cast<char>(c));
        } else if (c >= 'A' && c <= 'F') {
            normalized.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            return Result<std::string>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Certificate SHA-256 thumbprint pin contains non-hex characters",
                0,
                "ipc.verify.pin_chars"));
        }
    }
    return Result<std::string>::ok(std::move(normalized));
}

Result<std::string> MutualSecurityVerifier::normalizeCanonicalPath(std::string_view path) {
    if (path.empty()) {
        return Result<std::string>::err(makeSecError(
            ErrorCode::InvalidArgument,
            "Canonical executable path must not be empty",
            0,
            "ipc.verify.empty_path"));
    }

    for (unsigned char c : path) {
        if (c < 0x20u || c == 0x7Fu) {
            return Result<std::string>::err(makeSecError(
                ErrorCode::InvalidArgument,
                "Canonical executable path contains control characters",
                0,
                "ipc.verify.path_control_chars"));
        }
    }

    std::string s(path);
    std::replace(s.begin(), s.end(), '/', '\\');

    // Strip Win32 extended-length prefix (\\?\C:\... -> C:\..., \\?\UNC\srv\share -> \\srv\share)
    if (s.starts_with(R"(\\?\UNC\)")) {
        s = R"(\\)" + s.substr(8);
    } else if (s.starts_with(R"(\\?\)")) {
        s.erase(0, 4);
    }

    // Must be an absolute drive path (e.g. C:\...) — reject relative paths and device paths
    const bool isDriveAbs = s.size() >= 3
        && std::isalpha(static_cast<unsigned char>(s[0])) != 0
        && s[1] == ':'
        && s[2] == '\\';
    if (!isDriveAbs) {
        return Result<std::string>::err(makeSecError(
            ErrorCode::InvalidArgument,
            "Canonical executable path must be an absolute local drive path",
            0,
            "ipc.verify.path_not_absolute"));
    }

    // Normalize drive letter to uppercase and reject any "." or ".." path traversal segments
    s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));

    // Reject duplicate separators or trailing backslash on file path
    if (s.find(R"(\\)") != std::string::npos || s.back() == '\\') {
        return Result<std::string>::err(makeSecError(
            ErrorCode::InvalidArgument,
            "Canonical executable path is not normalized",
            0,
            "ipc.verify.path_not_normalized"));
    }

    size_t pos = 3;
    while (pos <= s.size()) {
        const size_t next = s.find('\\', pos);
        const std::string_view segment = (next == std::string::npos)
            ? std::string_view(s).substr(pos)
            : std::string_view(s).substr(pos, next - pos);
        if (segment.empty() || segment == "." || segment == "..") {
            return Result<std::string>::err(makeSecError(
                ErrorCode::InvalidArgument,
                "Canonical executable path contains invalid or traversal segment",
                0,
                "ipc.verify.path_traversal"));
        }
        if (next == std::string::npos) {
            break;
        }
        pos = next + 1;
    }

    return Result<std::string>::ok(std::move(s));
}

bool MutualSecurityVerifier::canonicalPathsEqual(std::string_view lhs, std::string_view rhs) {
    auto wLhs = utf8ToWide(lhs);
    auto wRhs = utf8ToWide(rhs);
    if (!wLhs.hasValue() || !wRhs.hasValue()) {
        return false;
    }
    return CompareStringOrdinal(
               wLhs.value().c_str(), static_cast<int>(wLhs.value().size()),
               wRhs.value().c_str(), static_cast<int>(wRhs.value().size()),
               TRUE) == CSTR_EQUAL;
}

Result<ProcessIdentitySnapshot> MutualSecurityVerifier::verifyExecutableFileOnDisk(
    std::string_view utf8FilePath) {
    auto wideRes = utf8ToWide(utf8FilePath);
    if (!wideRes.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(wideRes.error());
    }

    HANDLE rawFile = CreateFileW(
        wideRes.value().c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (rawFile == INVALID_HANDLE_VALUE) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::NotFound,
            "Failed to open executable file on disk",
            GetLastError(),
            "ipc.verify.open_disk_file"));
    }
    UniqueHandle file(rawFile);

    auto finalPathWRes = queryFinalPathByHandle(file.handle);
    if (!finalPathWRes.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(finalPathWRes.error());
    }
    auto finalPathUtf8Res = wideToUtf8(finalPathWRes.value());
    if (!finalPathUtf8Res.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(finalPathUtf8Res.error());
    }
    auto normPathRes = normalizeCanonicalPath(finalPathUtf8Res.value());
    if (!normPathRes.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(normPathRes.error());
    }

    const AuthenticodeResult sig = verifyAuthenticodeOnHandle(file.handle, finalPathWRes.value());

    ProcessIdentitySnapshot snap;
    snap.canonicalExecutablePath = std::move(normPathRes.value());
    snap.authenticodeValid = sig.valid;
    snap.leafCertSha256 = sig.leafCertSha256;
    return Result<ProcessIdentitySnapshot>::ok(std::move(snap));
}

Result<ProcessIdentitySnapshot> MutualSecurityVerifier::verifyPeer(
    uint32_t pid,
    const PeerVerificationPolicy& policy) const {
    if (pid == 0) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Peer PID must be non-zero",
            0,
            "ipc.verify.pid_zero"));
    }

    if (policy.expectedUserSid.empty()) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::InvalidArgument,
            "Verification policy missing expectedUserSid",
            0,
            "ipc.verify.policy_sid"));
    }

    auto expectedPathRes = normalizeCanonicalPath(policy.expectedCanonicalPath);
    if (!expectedPathRes.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(expectedPathRes.error());
    }

    // Compile-time enforced Release policy: unsigned dev mode is NEVER permitted in Release.
    const bool unsignedDevAllowed = isUnsignedDevAllowedInBuild() && policy.allowUnsignedDev;

    std::string normalizedPin;
    if (!unsignedDevAllowed) {
        const std::string_view rawPin = !policy.pinnedCertSha256.empty()
            ? std::string_view(policy.pinnedCertSha256)
            : std::string_view{};
        auto pinRes = normalizeSha256Thumbprint(rawPin);
        if (!pinRes.hasValue()) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Missing or malformed SHA-256 certificate pin; refusing peer authentication",
                0,
                "ipc.verify.pin_required"));
        }
        normalizedPin = std::move(pinRes.value());
    }

    auto snapRes = inspector_->inspectProcess(pid);
    if (!snapRes.hasValue()) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            snapRes.error().message,
            snapRes.error().win32Error,
            snapRes.error().context));
    }
    const ProcessIdentitySnapshot& snap = snapRes.value();

    if (snap.pid != pid || snap.creationTimeFileTime == 0) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Peer process identity snapshot has invalid PID or creation time",
            0,
            "ipc.verify.identity_invalid"));
    }

    if (snap.sessionId != policy.expectedSessionId) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Peer Windows Session ID does not match expected session",
            0,
            "ipc.verify.session_mismatch"));
    }

    if (!IpcSessionState::constantTimeEquals(snap.userSid, policy.expectedUserSid)) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Peer User SID does not match expected user",
            0,
            "ipc.verify.sid_mismatch"));
    }

    auto actualPathRes = normalizeCanonicalPath(snap.canonicalExecutablePath);
    if (!actualPathRes.hasValue()
        || !canonicalPathsEqual(actualPathRes.value(), expectedPathRes.value())) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Peer canonical executable path does not match expected binary",
            0,
            "ipc.verify.path_mismatch"));
    }

    const bool mustBeElevated =
        policy.requireElevated || (policy.expectedRole == PeerRole::ElevatedHelperServer);
    if (mustBeElevated && !snap.isElevated) {
        return Result<ProcessIdentitySnapshot>::err(makeSecError(
            ErrorCode::IpcSecurityViolation,
            "Elevated helper peer token is not elevated",
            0,
            "ipc.verify.not_elevated"));
    }

    if (!unsignedDevAllowed) {
        if (!snap.authenticodeValid) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer executable failed WinVerifyTrust Authenticode validation",
                0,
                "ipc.verify.unsigned_or_untrusted"));
        }

        auto actualThumbRes = normalizeSha256Thumbprint(snap.leafCertSha256);
        if (!actualThumbRes.hasValue()
            || !IpcSessionState::constantTimeEquals(actualThumbRes.value(), normalizedPin)) {
            return Result<ProcessIdentitySnapshot>::err(makeSecError(
                ErrorCode::IpcSecurityViolation,
                "Peer Authenticode leaf certificate SHA-256 thumbprint does not match pin",
                0,
                "ipc.verify.thumbprint_mismatch"));
        }
    }

    ProcessIdentitySnapshot verified = snap;
    verified.canonicalExecutablePath = std::move(actualPathRes.value());
    return Result<ProcessIdentitySnapshot>::ok(std::move(verified));
}

} // namespace lcc::ipc
