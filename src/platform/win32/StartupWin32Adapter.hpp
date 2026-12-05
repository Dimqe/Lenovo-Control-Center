#pragma once

#include "StartupService.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::platform::win32 {

/// Layer 4 Win32 Startup Manager adapter.
/// Reads HKCU/HKLM Run & RunOnce, StartupApproved\Run & StartupFolder (exact 12-byte
/// REG_BINARY), User/Common Startup folders (skipping reparse points), and non-system
/// Windows Task Scheduler 2.0 COM tasks (zero shell execution).
class StartupWin32Adapter final : public optimizer::IStartupAdapter {
public:
    StartupWin32Adapter() = default;
    ~StartupWin32Adapter() override = default;

    StartupWin32Adapter(const StartupWin32Adapter&) = delete;
    StartupWin32Adapter& operator=(const StartupWin32Adapter&) = delete;

    [[nodiscard]] Result<std::vector<optimizer::StartupEntry>> enumerateEntries() override;
    [[nodiscard]] Result<optimizer::StartupEntry> readEntry(
        optimizer::StartupLocation location,
        std::string_view entryName) override;
    [[nodiscard]] Result<void> writeStartupApproved(
        optimizer::StartupLocation location,
        std::string_view entryName,
        const std::array<uint8_t, 12>& bytes) override;
    [[nodiscard]] Result<void> deleteStartupApproved(
        optimizer::StartupLocation location,
        std::string_view entryName) override;
    [[nodiscard]] Result<void> setScheduledTaskEnabled(
        std::string_view taskName,
        bool enabled) override;
    [[nodiscard]] uint64_t currentUtcFileTime() const noexcept override;

    /// Direct Win32 HKCU subkey helpers exposed for isolated integration tests
    /// against temporary HKCU test keys without mutating real user startup entries.
    struct RawApprovalReadResult {
        optimizer::StartupApprovalFormat format{optimizer::StartupApprovalFormat::Absent};
        bool enabled{true};
        std::optional<std::array<uint8_t, 12>> rawBytes;
    };

    [[nodiscard]] static Result<RawApprovalReadResult> readApprovalFromHkcuSubkey(
        std::wstring_view subkeyPath,
        std::string_view valueName);
    [[nodiscard]] static Result<void> writeApprovalToHkcuSubkey(
        std::wstring_view subkeyPath,
        std::string_view valueName,
        const std::array<uint8_t, 12>& bytes);
    [[nodiscard]] static Result<void> deleteApprovalFromHkcuSubkey(
        std::wstring_view subkeyPath,
        std::string_view valueName);
};

} // namespace lcc::platform::win32
