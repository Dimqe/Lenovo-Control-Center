#pragma once

#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/Result.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::optimizer {

enum class StorageEntryKind : uint8_t {
    Directory = 0,
    File = 1,
};

struct StorageNode {
    std::string name;
    std::string fullPath;
    StorageEntryKind kind{StorageEntryKind::Directory};
    uint64_t sizeBytes{0};
    uint64_t fileCount{0};
    uint64_t directoryCount{0};
    double percentOfParent{0.0};
    std::vector<StorageNode> children;
};

struct StorageBreadcrumb {
    std::string name;
    std::string fullPath;
};

struct StorageScanStats {
    uint64_t totalBytes{0};
    uint64_t totalFiles{0};
    uint64_t totalDirectories{0};
    uint64_t skippedReparseCount{0};
    uint64_t skippedPlaceholderCount{0};
    uint64_t accessDeniedCount{0};
    uint64_t errorCount{0};
    uint64_t elapsedMs{0};
    bool cancelled{false};
};

struct StorageScanProgress {
    uint64_t scannedBytes{0};
    uint64_t scannedFiles{0};
    uint64_t scannedDirectories{0};
    uint64_t skippedReparseCount{0};
    uint64_t skippedPlaceholderCount{0};
    uint64_t accessDeniedCount{0};
    std::string currentPath;
};

struct StorageScanReport {
    std::string canonicalRoot;
    StorageNode root;
    StorageScanStats stats;
};

struct StorageScanOptions {
    uint32_t maxDepth{32};
    uint32_t workerThreads{0}; // 0 = auto (clamped 1..8)
};

struct StorageVolumeInfo {
    std::string rootPath;   // e.g. "C:\\"
    std::string label;      // Volume label or empty
    std::string fileSystem; // e.g. "NTFS"
    uint64_t totalBytes{0};
    uint64_t freeBytes{0};
    uint64_t usedBytes{0};
};

using StorageProgressCallback = std::function<void(const StorageScanProgress&)>;

// Pure Layer 3 validation, path-containment, sorting, and drill-down helpers.
[[nodiscard]] Result<void> validateStoragePathInput(std::string_view rawPath);

[[nodiscard]] std::string normalizeStoragePathForCompare(std::string_view path);

[[nodiscard]] bool isStoragePathWithinRoot(
    std::string_view canonicalRoot,
    std::string_view canonicalTarget) noexcept;

void sortAndComputePercentages(StorageNode& node);

[[nodiscard]] const StorageNode* findStorageNodeByPath(
    const StorageNode& root,
    std::string_view targetPath) noexcept;

[[nodiscard]] std::vector<StorageBreadcrumb> buildStorageBreadcrumbs(
    const StorageNode& root,
    std::string_view currentPath);

[[nodiscard]] std::string formatByteSize(uint64_t bytes);

/// Pure Layer 3 adapter interface implemented by StorageScannerWin32 in Layer 4.
class IStorageScannerAdapter {
public:
    virtual ~IStorageScannerAdapter() = default;

    [[nodiscard]] virtual Result<StorageScanReport> scanDirectory(
        std::string_view rootPath,
        const StorageScanOptions& options,
        std::stop_token stopToken,
        const StorageProgressCallback& onProgress) = 0;

    [[nodiscard]] virtual Result<std::vector<StorageVolumeInfo>> listVolumes() const = 0;

    [[nodiscard]] virtual Result<void> openInExplorer(std::string_view targetPath) const = 0;
};

/// Layer 3 NTFS-safe Storage Analyzer service (pure C++20, zero <windows.h>, zero Qt).
/// Enforces single-flight concurrency (`ErrorCode::AlreadyRunning`) and fast
/// cooperative cancellation via `std::stop_token` (`< 100 ms`).
class StorageAnalyzerService final {
public:
    static constexpr uint32_t kMinMaxDepth = 1u;
    static constexpr uint32_t kMaxMaxDepth = 64u;
    static constexpr uint32_t kMaxWorkerThreads = 8u;

    explicit StorageAnalyzerService(std::shared_ptr<IStorageScannerAdapter> adapter);

    ~StorageAnalyzerService() = default;

    StorageAnalyzerService(const StorageAnalyzerService&) = delete;
    StorageAnalyzerService& operator=(const StorageAnalyzerService&) = delete;

    /// Scans `rootPath` and returns an aggregated, sorted tree for Drill-Down UI.
    /// Rejects overlapping scans with `ErrorCode::AlreadyRunning`.
    /// Returns `ErrorCode::Cancelled` if cancelled via `callerStopToken` or `cancelScan()`.
    [[nodiscard]] Result<StorageScanReport> scan(
        std::string_view rootPath,
        const StorageScanOptions& options = {},
        std::stop_token callerStopToken = {},
        StorageProgressCallback onProgress = {});

    /// Requests immediate cooperative cancellation of the currently active scan.
    void cancelScan() noexcept;

    [[nodiscard]] bool isScanning() const noexcept {
        return scanning_.load(std::memory_order_acquire);
    }

    [[nodiscard]] Result<std::vector<StorageVolumeInfo>> listVolumes() const;

    /// Validates `targetPath` and asks the platform adapter to reveal/open it in Windows Explorer.
    [[nodiscard]] Result<void> openInExplorer(std::string_view targetPath) const;

private:
    std::shared_ptr<IStorageScannerAdapter> adapter_;
    std::atomic<bool> scanning_{false};

    mutable std::mutex stopMutex_;
    std::shared_ptr<std::stop_source> activeStopSource_;
};

} // namespace lcc::optimizer
