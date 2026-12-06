#pragma once

#include "StorageAnalyzerService.hpp"

#include <cstdint>
#include <stop_token>
#include <string_view>
#include <vector>

namespace lcc::platform::win32 {

/// Layer 4 Win32 multi-threaded NTFS-safe Storage Scanner adapter.
///
/// Security & reliability guarantees:
/// - Enumerates with `FindFirstFileExW(..., FindExInfoBasic, ..., FIND_FIRST_EX_LARGE_FETCH)`.
/// - Never traverses `FILE_ATTRIBUTE_REPARSE_POINT` (NTFS junctions, directory/file symlinks,
///   mount points) and re-verifies subdirectory handles with `FILE_FLAG_OPEN_REPARSE_POINT`
///   to prevent TOCTOU junction swaps and infinite directory cycles.
/// - Never opens or hydrates cloud placeholders (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`,
///   `FILE_ATTRIBUTE_RECALL_ON_OPEN`, `FILE_ATTRIBUTE_OFFLINE`), protecting OneDrive Files On-Demand.
/// - Cooperative `< 100 ms` cancellation via `std::stop_token` + `std::condition_variable_any`.
/// - Runs strictly under `asInvoker` (Standard User).
class StorageScannerWin32 final : public optimizer::IStorageScannerAdapter {
public:
    StorageScannerWin32() = default;
    ~StorageScannerWin32() override = default;

    StorageScannerWin32(const StorageScannerWin32&) = delete;
    StorageScannerWin32& operator=(const StorageScannerWin32&) = delete;

    [[nodiscard]] Result<optimizer::StorageScanReport> scanDirectory(
        std::string_view rootPath,
        const optimizer::StorageScanOptions& options,
        std::stop_token stopToken,
        const optimizer::StorageProgressCallback& onProgress) override;

    [[nodiscard]] Result<std::vector<optimizer::StorageVolumeInfo>> listVolumes() const override;

    [[nodiscard]] Result<void> openInExplorer(std::string_view targetPath) const override;

    /// Pure Win32 attribute classification helpers (exposed for unit/security tests).
    [[nodiscard]] static constexpr bool isReparsePointAttributes(uint32_t win32Attributes) noexcept {
        return (win32Attributes & 0x00000400u) != 0u; // FILE_ATTRIBUTE_REPARSE_POINT
    }

    [[nodiscard]] static constexpr bool isCloudPlaceholderAttributes(uint32_t win32Attributes) noexcept {
        // FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS (0x00400000)
        // | FILE_ATTRIBUTE_RECALL_ON_OPEN (0x00040000)
        // | FILE_ATTRIBUTE_OFFLINE (0x00001000)
        return (win32Attributes & (0x00400000u | 0x00040000u | 0x00001000u)) != 0u;
    }
};

} // namespace lcc::platform::win32
