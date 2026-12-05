#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace lcc::ipc {

enum class PeerRole : uint8_t {
    UiClient = 0,
    ElevatedHelperServer = 1,
};

/// Verified snapshot of a connected peer process's OS identity and executable Authenticode trust.
struct ProcessIdentitySnapshot {
    uint32_t pid{0};
    uint64_t creationTimeFileTime{0};
    uint32_t sessionId{0};
    std::string userSid;
    bool isElevated{false};
    std::string canonicalExecutablePath;
    bool authenticodeValid{false};
    std::string leafCertSha256; // 64 lowercase hex chars when authenticodeValid == true
};

/// Narrow abstraction for inspecting a peer process by PID (or verifying an executable file).
/// Production always uses Win32ProcessIdentityInspector; tests may inject a deterministic mock
/// without weakening production MutualSecurityVerifier policy enforcement.
class IProcessIdentityInspector {
public:
    virtual ~IProcessIdentityInspector() = default;

    /// Inspects a live process by PID: opens the process handle, checks liveness & creation time
    /// (PID-reuse guard), reads Session ID / User SID / TokenElevation, opens the actual executable
    /// image handle, resolves its canonical path via GetFinalPathNameByHandleW, and verifies its
    /// Authenticode signature + leaf signer SHA-256 thumbprint via WinVerifyTrust on that file handle.
    [[nodiscard]] virtual Result<ProcessIdentitySnapshot> inspectProcess(uint32_t pid) const = 0;
};

/// Expected identity and signature policy for authenticating a peer over Named Pipe IPC.
struct PeerVerificationPolicy {
    PeerRole expectedRole{PeerRole::UiClient};
    uint32_t expectedSessionId{0};
    std::string expectedUserSid;
    std::string expectedCanonicalPath;
    bool requireElevated{false};
    std::string pinnedCertSha256;
    /// Effective ONLY in Debug builds compiled with LCC_ALLOW_UNSIGNED_IPC_DEV=ON.
    /// Unconditionally ignored (forced false at compile time) in Release / NDEBUG builds.
    bool allowUnsignedDev{false};
};

/// Mutually verifies peer process identity (PID, CreationTime, Session ID, User SID, canonical
/// executable path, server elevation, WinVerifyTrust Authenticode signature, and pinned SHA-256
/// leaf certificate thumbprint) fail-closed (ARCHITECTURE.md §6.1, SECURITY.md §3.3).
///
/// LGPLv3 compliance (DEPENDENCIES.md §7.5): Verifies only the peer PE executable image
/// (legion-ui.exe / legion-helper.exe), never dynamic Qt .dll libraries.
class MutualSecurityVerifier final {
public:
    explicit MutualSecurityVerifier(
        std::shared_ptr<const IProcessIdentityInspector> inspector = nullptr);

    /// Returns the production Win32 process identity inspector.
    [[nodiscard]] static std::shared_ptr<const IProcessIdentityInspector> createWin32Inspector();

    /// Returns true if this binary was compiled in Debug with LCC_ALLOW_UNSIGNED_IPC_DEV=ON.
    /// Always returns false in Release builds.
    [[nodiscard]] static constexpr bool isUnsignedDevAllowedInBuild() noexcept {
#if !defined(NDEBUG) && defined(LCC_ALLOW_UNSIGNED_IPC_DEV) && (LCC_ALLOW_UNSIGNED_IPC_DEV != 0)
        return true;
#else
        return false;
#endif
    }

    /// Returns the compile-time configured Release certificate SHA-256 pin (LCC_RELEASE_CERT_SHA256).
    [[nodiscard]] static std::string configuredReleaseCertPin();

    /// Validates and normalizes a 64-character hex SHA-256 certificate thumbprint to lowercase.
    [[nodiscard]] static Result<std::string> normalizeSha256Thumbprint(std::string_view pin);

    /// Normalizes a canonical Windows path (strips \\?\ prefix, normalizes slashes, rejects
    /// relative paths or '..' traversal segments).
    [[nodiscard]] static Result<std::string> normalizeCanonicalPath(std::string_view path);

    /// Case-insensitive ordinal path equality on normalized canonical Windows paths.
    [[nodiscard]] static bool canonicalPathsEqual(std::string_view lhs, std::string_view rhs);

    /// Directly verifies an executable file on disk using real Win32 GetFinalPathNameByHandleW
    /// + WinVerifyTrust + leaf signer SHA-256 thumbprint extraction (for diagnostics & tests).
    [[nodiscard]] static Result<ProcessIdentitySnapshot> verifyExecutableFileOnDisk(
        std::string_view utf8FilePath);

    /// Verifies peer process `pid` against `policy`. Fails closed on any error or mismatch.
    [[nodiscard]] Result<ProcessIdentitySnapshot> verifyPeer(
        uint32_t pid,
        const PeerVerificationPolicy& policy) const;

private:
    std::shared_ptr<const IProcessIdentityInspector> inspector_;
};

} // namespace lcc::ipc
