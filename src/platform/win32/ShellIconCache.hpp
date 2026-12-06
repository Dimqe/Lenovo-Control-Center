#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace lcc::platform::win32 {

struct IconCacheEntry {
    std::string cacheKey;
    std::filesystem::path pngPath;
    bool cacheHit{false};
    bool recoveredCorruptEntry{false};
};

/// Layer 4 Disk Icon Cache (`%LOCALAPPDATA%\LegionControlCenter\cache\icons\`).
///
/// Guarantees:
/// - Extracts native Windows icons via `SHGetFileInfoW` (`SHGFI_ICON | SHGFI_LARGEICON`)
///   and caches them as PNG files keyed by `(canonicalPath, lastWriteTime)`.
/// - Rejects reparse points and OneDrive cloud placeholders (`FILE_FLAG_OPEN_REPARSE_POINT`).
/// - Validates cached PNG integrity; automatically recovers from corrupt/0-byte cache files
///   by re-extracting and replacing atomically via `.tmp` + `MoveFileExW`.
/// - Performs blocking I/O and MUST NOT be called on the UI thread.
class ShellIconCache final {
public:
    explicit ShellIconCache(std::filesystem::path cacheDir = defaultCacheDirectory());
    ~ShellIconCache() = default;

    ShellIconCache(const ShellIconCache&) = delete;
    ShellIconCache& operator=(const ShellIconCache&) = delete;

    [[nodiscard]] static std::filesystem::path defaultCacheDirectory();

    /// Computes a deterministic 128-bit hex key for `(canonicalPath, lastWriteTime)`.
    [[nodiscard]] static std::string computeCacheKey(
        std::string_view canonicalPath,
        uint64_t lastWriteTimeFileTime);

    /// Resolves cached icon PNG or extracts & persists it atomically.
    [[nodiscard]] Result<IconCacheEntry> resolveOrExtractIcon(std::string_view targetPathUtf8);

    /// Removes all cached PNG files in cacheDir.
    [[nodiscard]] Result<void> clearCache();

    [[nodiscard]] std::filesystem::path cacheDirectory() const { return cacheDir_; }

private:
    std::filesystem::path cacheDir_;
    mutable std::mutex mutex_;
};

} // namespace lcc::platform::win32
