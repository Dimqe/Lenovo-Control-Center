#pragma once

#include "CleanerService.hpp"

#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>

namespace lcc::platform::win32 {

/// Layer 4 Win32 Safe Temp Cleaner adapter.
/// Uses GetFinalPathNameByHandleW canonicalization, FILE_FLAG_OPEN_REPARSE_POINT,
/// strict reparse-point & OneDrive placeholder rejection, TOCTOU lastWriteTime
/// verification prior to deletion, and SHFileOperationW(FOF_ALLOWUNDO) Recycle Bin.
class TempCleanerWin32 final : public optimizer::ITempCleanerAdapter {
public:
    TempCleanerWin32() = default;
    ~TempCleanerWin32() override = default;

    TempCleanerWin32(const TempCleanerWin32&) = delete;
    TempCleanerWin32& operator=(const TempCleanerWin32&) = delete;

    [[nodiscard]] Result<optimizer::CategoryScanResult> scanCategory(
        optimizer::CleanerCategory category,
        uint32_t minAgeHours,
        std::stop_token stopToken) override;

    [[nodiscard]] Result<optimizer::CleanerDeleteOutcome> deleteFileSafe(
        const optimizer::CleanerCandidate& candidate,
        bool useRecycleBin) override;

    [[nodiscard]] Result<optimizer::WindowsTempPurgeResult> purgeWindowsTemp(
        uint32_t minAgeHours,
        bool dryRun,
        std::stop_token stopToken) override;

    [[nodiscard]] bool pathExists(std::string_view canonicalPath) const override;
    [[nodiscard]] uint64_t currentUtcFileTime() const noexcept override;

    /// Isolated directory scanner exposed for live Win32 NTFS integration tests
    /// against temporary sandbox folders without touching real user directories.
    [[nodiscard]] static Result<optimizer::CategoryScanResult> scanExplicitDirectoryForTest(
        std::wstring_view dirPath,
        optimizer::CleanerCategory category,
        uint32_t minAgeHours,
        std::stop_token stopToken = {});
};

} // namespace lcc::platform::win32
