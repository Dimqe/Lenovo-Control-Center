#include "ShellIconCache.hpp"

#include <QImage>
#include <QString>

#include <windows.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>

#include <array>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <utility>

namespace lcc::platform::win32 {

namespace {

constexpr DWORD kPlaceholderMask =
    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE;

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    (void)WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

uint64_t fnv1a64(std::string_view data, uint64_t seed) noexcept {
    uint64_t h = seed;
    for (unsigned char b : data) {
        h ^= static_cast<uint64_t>(b);
        h *= 1099511628211ULL;
    }
    return h;
}

bool isValidCachedPng(const std::filesystem::path& pngPath) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(pngPath, ec);
    if (ec || sz < 16u || sz > 4u * 1024u * 1024u) {
        return false;
    }
    std::ifstream ifs(pngPath, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    std::array<unsigned char, 8> sig{};
    ifs.read(reinterpret_cast<char*>(sig.data()), static_cast<std::streamsize>(sig.size()));
    static constexpr std::array<unsigned char, 8> kPngSig = {
        0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au
    };
    if (!ifs.good() || sig != kPngSig) {
        return false;
    }
    QImage img;
    return img.load(QString::fromStdWString(pngPath.wstring()), "PNG") && !img.isNull();
}

} // namespace

std::filesystem::path ShellIconCache::defaultCacheDirectory() {
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &localAppData)) &&
        localAppData != nullptr) {
        std::filesystem::path p(localAppData);
        CoTaskMemFree(localAppData);
        return p / L"LegionControlCenter" / L"cache" / L"icons";
    }
    return std::filesystem::temp_directory_path() / L"LegionControlCenter" / L"cache" / L"icons";
}

std::string ShellIconCache::computeCacheKey(
    std::string_view canonicalPath,
    uint64_t lastWriteTimeFileTime) {
    std::string lowered;
    lowered.reserve(canonicalPath.size() + 24u);
    for (char c : canonicalPath) {
        lowered.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    lowered.push_back('|');
    lowered.append(std::to_string(lastWriteTimeFileTime));

    const uint64_t h1 = fnv1a64(lowered, 14695981039346656037ULL);
    const uint64_t h2 = fnv1a64(lowered, 0x9E3779B97F4A7C15ULL ^ lastWriteTimeFileTime);
    char hex[33] = {};
    std::snprintf(hex, sizeof(hex), "%016llx%016llx",
        static_cast<unsigned long long>(h1),
        static_cast<unsigned long long>(h2));
    return std::string(hex);
}

ShellIconCache::ShellIconCache(std::filesystem::path cacheDir)
    : cacheDir_(std::move(cacheDir)) {}

Result<IconCacheEntry> ShellIconCache::resolveOrExtractIcon(std::string_view targetPathUtf8) {
    if (targetPathUtf8.empty() || targetPathUtf8.find("..") != std::string_view::npos) {
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Icon target path is empty or contains traversal.",
            .win32Error = 0,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    const std::wstring rawW = utf8ToWide(targetPathUtf8);
    if (rawW.empty()) {
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Icon target path is not valid UTF-8.",
            .win32Error = 0,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    HANDLE hFile = CreateFileW(
        rawW.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return Result<IconCacheEntry>::err(Error{
            .code = (err == ERROR_ACCESS_DENIED) ? ErrorCode::AccessDenied : ErrorCode::NotFound,
            .message = "Unable to access target for icon extraction.",
            .win32Error = err,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(hFile, &info)) {
        const DWORD err = GetLastError();
        CloseHandle(hFile);
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to query file metadata for icon cache.",
            .win32Error = err,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (info.dwFileAttributes & kPlaceholderMask) != 0) {
        CloseHandle(hFile);
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Icon extraction skipped for reparse point or cloud placeholder.",
            .win32Error = 0,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    wchar_t finalBuf[MAX_PATH * 4] = {};
    const DWORD finalLen = GetFinalPathNameByHandleW(
        hFile, finalBuf, static_cast<DWORD>(std::size(finalBuf)), FILE_NAME_NORMALIZED);
    CloseHandle(hFile);
    if (finalLen == 0 || finalLen >= std::size(finalBuf)) {
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to canonicalize path for icon extraction.",
            .win32Error = GetLastError(),
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    std::wstring canonicalW(finalBuf, finalLen);
    if (canonicalW.starts_with(L"\\\\?\\")) {
        canonicalW = canonicalW.substr(4);
    }

    ULARGE_INTEGER wt{};
    wt.LowPart = info.ftLastWriteTime.dwLowDateTime;
    wt.HighPart = info.ftLastWriteTime.dwHighDateTime;
    const std::string key = computeCacheKey(wideToUtf8(canonicalW), wt.QuadPart);

    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    std::filesystem::create_directories(cacheDir_, ec);

    const std::filesystem::path pngPath = cacheDir_ / (key + ".png");
    bool recoveredCorrupt = false;
    if (std::filesystem::exists(pngPath, ec)) {
        if (isValidCachedPng(pngPath)) {
            return Result<IconCacheEntry>::ok(IconCacheEntry{
                .cacheKey = key,
                .pngPath = pngPath,
                .cacheHit = true,
                .recoveredCorruptEntry = false,
            });
        }
        // Corrupt or truncated cache file detected — remove and regenerate.
        std::filesystem::remove(pngPath, ec);
        recoveredCorrupt = true;
    }

    SHFILEINFOW sfi{};
    const DWORD_PTR shRes = SHGetFileInfoW(
        canonicalW.c_str(),
        0,
        &sfi,
        sizeof(sfi),
        SHGFI_ICON | SHGFI_LARGEICON);
    if (shRes == 0 || sfi.hIcon == nullptr) {
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "SHGetFileInfoW failed to extract shell icon.",
            .win32Error = GetLastError(),
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    const QImage iconImage = QImage::fromHICON(sfi.hIcon);
    DestroyIcon(sfi.hIcon);
    if (iconImage.isNull()) {
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to convert extracted HICON to PNG image.",
            .win32Error = 0,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    const std::filesystem::path tmpPath = cacheDir_ / (key + ".png.tmp");
    if (!iconImage.save(QString::fromStdWString(tmpPath.wstring()), "PNG")) {
        std::filesystem::remove(tmpPath, ec);
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to write temporary icon cache PNG.",
            .win32Error = 0,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    if (!MoveFileExW(tmpPath.c_str(), pngPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        std::filesystem::remove(tmpPath, ec);
        return Result<IconCacheEntry>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to atomically commit icon cache PNG.",
            .win32Error = err,
            .context = "ShellIconCache::resolveOrExtractIcon",
        });
    }

    return Result<IconCacheEntry>::ok(IconCacheEntry{
        .cacheKey = key,
        .pngPath = pngPath,
        .cacheHit = false,
        .recoveredCorruptEntry = recoveredCorrupt,
    });
}

Result<void> ShellIconCache::clearCache() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    if (!std::filesystem::exists(cacheDir_, ec)) {
        return Result<void>::ok();
    }
    for (const auto& entry : std::filesystem::directory_iterator(cacheDir_, ec)) {
        if (entry.is_regular_file(ec)) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
    return Result<void>::ok();
}

} // namespace lcc::platform::win32
