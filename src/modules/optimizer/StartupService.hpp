#pragma once

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IPrivilegedActionClient.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/contracts/Result.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::optimizer {

enum class StartupLocation : uint8_t {
    HkcuRun = 0,
    HkcuRunOnce = 1,
    HklmRun = 2,
    HklmRunOnce = 3,
    UserStartupFolder = 4,
    CommonStartupFolder = 5,
    ScheduledTask = 6,
};

enum class StartupApprovalFormat : uint8_t {
    Absent = 0,        // No StartupApproved record exists yet (default enabled)
    Valid = 1,         // Exact 12-byte REG_BINARY with recognized state DWORD
    Unsupported = 2,   // Non-binary, wrong length, or unknown state flags -> read-only
    NotApplicable = 3, // RunOnce or ScheduledTask
};

struct StartupEntry {
    std::string id;
    StartupLocation location{StartupLocation::HkcuRun};
    std::string entryName;
    std::string command;
    std::string publisher;
    std::string taskFolder;
    bool enabled{true};
    bool requiresElevation{false};
    bool canToggle{true};
    std::string readOnlyReason;
    StartupApprovalFormat approvalFormat{StartupApprovalFormat::Absent};
    std::optional<std::array<uint8_t, 12>> rawApprovalBytes;
};

struct ParsedApprovalState {
    StartupApprovalFormat format{StartupApprovalFormat::Unsupported};
    bool enabled{true};
};

/// Pure C++20 parser for Windows 11 StartupApproved\Run and StartupApproved\StartupFolder
/// 12-byte REG_BINARY values. Recognizes only exact 12-byte records with bytes [1..3] == 0x00
/// and byte[0] in {0x02, 0x03, 0x06, 0x07}. Any other payload returns Unsupported (read-only).
[[nodiscard]] ParsedApprovalState parseStartupApprovedBytes(std::span<const uint8_t> raw) noexcept;

/// Builds the next 12-byte StartupApproved payload while preserving known upper flag bits
/// (e.g. 0x06 <-> 0x07, 0x02 <-> 0x03). Writes currentFileTimeUtc into bytes [4..11] on
/// disable and zeroes on enable.
[[nodiscard]] std::array<uint8_t, 12> buildToggledApprovalBytes(
    const std::optional<std::array<uint8_t, 12>>& original,
    bool enable,
    uint64_t currentFileTimeUtc) noexcept;

[[nodiscard]] std::string encodeApprovalHex(const std::array<uint8_t, 12>& bytes);
[[nodiscard]] std::optional<std::array<uint8_t, 12>> decodeApprovalHex(std::string_view hex);

[[nodiscard]] std::string_view startupLocationToString(StartupLocation loc) noexcept;
[[nodiscard]] std::optional<StartupLocation> startupLocationFromString(std::string_view s) noexcept;
[[nodiscard]] std::string makeStartupEntryId(StartupLocation loc, std::string_view entryName);

/// Returns true if the startup entry belongs to a protected Windows security component
/// (SECURITY.md §6: never disable Defender / SecurityHealth).
[[nodiscard]] bool isProtectedSecurityStartupEntry(StartupLocation loc, std::string_view entryName) noexcept;

/// Multi-factor system Scheduled Task detector (checks folder path, author/MUI string,
/// SYSTEM/Service principals, and hidden flag — never relies on folder name alone).
[[nodiscard]] bool isSystemScheduledTask(
    std::string_view taskPath,
    std::string_view author,
    std::string_view principalUserId,
    bool isHidden) noexcept;

/// Validates entryName against the same strict character rules enforced by
/// CommandAllowlistValidator (1..255 bytes, no control chars, no '\', '/', '..').
[[nodiscard]] bool isValidStartupEntryName(std::string_view name) noexcept;

/// Pure Layer 3 adapter interface implemented by StartupWin32Adapter in Layer 4.
class IStartupAdapter {
public:
    virtual ~IStartupAdapter() = default;

    [[nodiscard]] virtual Result<std::vector<StartupEntry>> enumerateEntries() = 0;
    [[nodiscard]] virtual Result<StartupEntry> readEntry(
        StartupLocation location,
        std::string_view entryName) = 0;
    [[nodiscard]] virtual Result<void> writeStartupApproved(
        StartupLocation location,
        std::string_view entryName,
        const std::array<uint8_t, 12>& bytes) = 0;
    [[nodiscard]] virtual Result<void> deleteStartupApproved(
        StartupLocation location,
        std::string_view entryName) = 0;
    [[nodiscard]] virtual Result<void> setScheduledTaskEnabled(
        std::string_view taskName,
        bool enabled) = 0;
    [[nodiscard]] virtual uint64_t currentUtcFileTime() const noexcept = 0;
};

/// Layer 3 Startup Manager service (pure C++20, zero <windows.h>, zero Qt).
class StartupService final {
public:
    static constexpr std::string_view kAuditModule = "optimizer";
    static constexpr std::string_view kAuditAction = "startup.set_enabled";

    StartupService(
        std::shared_ptr<IStartupAdapter> adapter,
        std::shared_ptr<IPrivilegedActionClient> privilegedClient = nullptr,
        std::shared_ptr<IAuditRepository> auditRepository = nullptr);

    /// Enumerates all startup entries and applies safety/read-only classification rules.
    [[nodiscard]] Result<std::vector<StartupEntry>> listEntries() const;

    /// Reversibly enables or disables `expectedEntry` after verifying live target identity.
    /// Never deletes Run/StartupFolder entries. Routes HKLM/CommonStartup/ScheduledTask
    /// through IPrivilegedActionClient (startup.set_hklm_enabled).
    [[nodiscard]] Result<StartupEntry> setEntryEnabled(
        const StartupEntry& expectedEntry,
        bool targetEnabled);

    /// Applies exact safety/read-only policy to a single StartupEntry.
    static void applyPolicy(StartupEntry& entry);

    [[nodiscard]] std::shared_ptr<IStartupAdapter> adapter() const noexcept { return adapter_; }
    [[nodiscard]] std::shared_ptr<IPrivilegedActionClient> privilegedClient() const noexcept {
        return privilegedClient_;
    }

private:
    std::shared_ptr<IStartupAdapter> adapter_;
    std::shared_ptr<IPrivilegedActionClient> privilegedClient_;
    std::shared_ptr<IAuditRepository> auditRepository_;
};

/// Conflict-safe IRollbackHandler for `startup.set_enabled`.
/// Verifies both state AND target identity (entryName, location, command, exact
/// StartupApproved bytes) before restoring byte-exact original state.
class StartupRollbackHandler final : public IRollbackHandler {
public:
    StartupRollbackHandler(
        std::shared_ptr<IStartupAdapter> adapter,
        std::shared_ptr<IPrivilegedActionClient> privilegedClient = nullptr);

    [[nodiscard]] std::string supportedAction() const override;
    [[nodiscard]] Result<void> verifyCanRollback(const AuditEntry& entry) const override;
    [[nodiscard]] Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override;

private:
    std::shared_ptr<IStartupAdapter> adapter_;
    std::shared_ptr<IPrivilegedActionClient> privilegedClient_;
};

} // namespace lcc::optimizer
