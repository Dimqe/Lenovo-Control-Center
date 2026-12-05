#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::ipc {

/// Diagnostic description of a single ACE inside a built PipeDacl (used for verification & tests).
struct DaclAceInfo {
    std::string sidString;
    uint32_t accessMask{0};
    bool isAllowAce{false};
};

/// Strict Windows Named Pipe DACL builder and RAII owner of SECURITY_ATTRIBUTES / SECURITY_DESCRIPTOR.
///
/// Security guarantees (ARCHITECTURE.md §6.1, SECURITY.md §3.2):
/// - Protected DACL (SE_DACL_PROTECTED) granting access strictly to:
///     1. Target interactive User SID (read/write pipe data only; NO FILE_CREATE_PIPE_INSTANCE,
///        NO WRITE_DAC, NO WRITE_OWNER, NO DELETE)
///     2. BUILTIN\Administrators (S-1-5-32-544)
///     3. NT AUTHORITY\SYSTEM (S-1-5-18)
/// - Explicitly rejects forbidden/broad principals (Everyone, Users, Authenticated Users, Anonymous).
/// - Never falls back to a NULL/default permissive DACL on failure.
/// - Zero <windows.h> leaked into public headers.
class PipeDacl final {
public:
    /// Explicit non-privileged client pipe access mask:
    /// (FILE_GENERIC_READ | FILE_GENERIC_WRITE) without FILE_CREATE_PIPE_INSTANCE (0x00000004).
    static constexpr uint32_t kUserPipeAccessMask = 0x0012019Bu;

    /// Explicit elevated/server pipe access mask for BUILTIN\Administrators and NT AUTHORITY\SYSTEM.
    static constexpr uint32_t kAdminPipeAccessMask = 0x001F01FFu; // FILE_ALL_ACCESS

    PipeDacl(PipeDacl&& other) noexcept;
    PipeDacl& operator=(PipeDacl&& other) noexcept;
    ~PipeDacl();

    PipeDacl(const PipeDacl&) = delete;
    PipeDacl& operator=(const PipeDacl&) = delete;

    /// Queries the current process token's User SID in canonical SDDL string form (e.g. "S-1-5-21-...").
    [[nodiscard]] static Result<std::string> currentProcessUserSid();

    /// Creates a strict protected PipeDacl for the specified target User SID string.
    /// Rejects empty, malformed, or overly broad group SIDs (Everyone, Users, Authenticated Users).
    [[nodiscard]] static Result<PipeDacl> createForUserSid(std::string_view userSidString);

    /// Creates a strict protected PipeDacl for the current process's User SID.
    [[nodiscard]] static Result<PipeDacl> createForCurrentUser();

    /// Returns true if the underlying SECURITY_ATTRIBUTES and protected DACL are valid.
    [[nodiscard]] bool isValid() const noexcept;

    /// Returns an opaque pointer to the owned Win32 SECURITY_ATTRIBUTES (for CreateNamedPipeW).
    [[nodiscard]] void* nativeSecurityAttributes() const noexcept;

    /// Inspects the actual Win32 DACL ACEs for audit and unit testing.
    [[nodiscard]] Result<std::vector<DaclAceInfo>> inspectAces() const;

    /// Returns true if the underlying security descriptor has SE_DACL_PROTECTED set.
    [[nodiscard]] bool isDaclProtected() const noexcept;

private:
    struct Impl;
    explicit PipeDacl(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::ipc
