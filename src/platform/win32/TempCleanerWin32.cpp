#include "TempCleanerWin32.hpp"

#include <windows.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>

#include <vector>

namespace lcc::platform::win32 {

namespace {

constexpr DWORD kPlaceholderMask =
    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN;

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

std::wstring stripExtendedPathPrefix(std::wstring p) {
    if (p.starts_with(L"\\\\?\\UNC\\")) {
        return L"\\\\" + p.substr(8);
    }
    if (p.starts_with(L"\\\\?\\")) {
        return p.substr(4);
    }
    return p;
}

uint64_t fileTimeToU64(const FILETIME& ft) noexcept {
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return ui.QuadPart;
}

uint64_t nowUtcFileTimeWin32() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return fileTimeToU64(ft);
}

/// Resolves canonical path via GetFinalPathNameByHandleW after confirming the handle
/// is NOT a reparse point or OneDrive placeholder.
bool canonicalizeNonReparsePath(
    std::wstring_view rawPath,
    bool isDirectory,
    std::string& outCanonicalUtf8,
    bool& outWasReparse,
    bool& outWasPlaceholder) {
    outWasReparse = false;
    outWasPlaceholder = false;
    outCanonicalUtf8.clear();

    const std::wstring pathStr(rawPath);
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (isDirectory ? FILE_FLAG_BACKUP_SEMANTICS : 0u);
    HANDLE h = CreateFileW(
        pathStr.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        flags,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) {
        CloseHandle(h);
        return false;
    }

    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        outWasReparse = true;
        CloseHandle(h);
        return false;
    }
    if ((info.dwFileAttributes & kPlaceholderMask) != 0) {
        outWasPlaceholder = true;
        CloseHandle(h);
        return false;
    }

    const DWORD needed = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        CloseHandle(h);
        return false;
    }
    std::wstring buf(static_cast<size_t>(needed) + 1u, L'\0');
    const DWORD written = GetFinalPathNameByHandleW(h, buf.data(), needed + 1u, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (written == 0) {
        return false;
    }
    buf.resize(written);
    outCanonicalUtf8 = wideToUtf8(stripExtendedPathPrefix(std::move(buf)));
    return !outCanonicalUtf8.empty();
}

std::wstring getKnownLocalAppData() {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw)) || raw == nullptr) {
        return {};
    }
    std::wstring out(raw);
    CoTaskMemFree(raw);
    return out;
}

std::wstring getSystemWindowsTempDir() {
    wchar_t winDir[MAX_PATH] = {};
    const UINT len = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    std::wstring path(winDir, len);
    if (!path.empty() && path.back() != L'\\') {
        path.push_back(L'\\');
    }
    path += L"Temp";
    return path;
}

std::vector<std::wstring> resolveCategoryDirectories(optimizer::CleanerCategory category) {
    std::vector<std::wstring> dirs;
    switch (category) {
        case optimizer::CleanerCategory::UserTemp: {
            wchar_t buf[MAX_PATH + 1] = {};
            const DWORD len = GetTempPathW(MAX_PATH, buf);
            if (len > 0 && len <= MAX_PATH) {
                std::wstring p(buf, len);
                while (p.size() > 3 && p.back() == L'\\') {
                    p.pop_back();
                }
                dirs.push_back(std::move(p));
            }
            break;
        }
        case optimizer::CleanerCategory::DirectXShaderCache: {
            const std::wstring local = getKnownLocalAppData();
            if (!local.empty()) {
                dirs.push_back(local + L"\\D3DSCache");
            }
            break;
        }
        case optimizer::CleanerCategory::ThumbnailCache: {
            const std::wstring local = getKnownLocalAppData();
            if (!local.empty()) {
                dirs.push_back(local + L"\\Microsoft\\Windows\\Explorer");
            }
            break;
        }
        case optimizer::CleanerCategory::WerDumps: {
            const std::wstring local = getKnownLocalAppData();
            if (!local.empty()) {
                dirs.push_back(local + L"\\Microsoft\\Windows\\WER\\ReportArchive");
                dirs.push_back(local + L"\\Microsoft\\Windows\\WER\\ReportQueue");
            }
            break;
        }
        case optimizer::CleanerCategory::WindowsTemp: {
            const std::wstring wt = getSystemWindowsTempDir();
            if (!wt.empty()) {
                dirs.push_back(wt);
            }
            break;
        }
    }
    return dirs;
}

void scanDirectoryRecursive(
    const std::wstring& dirPath,
    const std::string& canonicalRoot,
    optimizer::CleanerCategory category,
    uint32_t minAgeHours,
    uint64_t nowFt,
    int depth,
    std::stop_token stopToken,
    optimizer::CategoryScanResult& out) {
    if (stopToken.stop_requested() || depth > 12) {
        return;
    }

    const std::wstring pattern = dirPath + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (stopToken.stop_requested()) {
            break;
        }
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            ++out.skippedReparseCount;
            continue;
        }
        if ((fd.dwFileAttributes & kPlaceholderMask) != 0) {
            ++out.skippedPlaceholderCount;
            continue;
        }

        const std::wstring childPath = dirPath + L"\\" + fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            // ThumbnailCache is strictly non-recursive in Explorer folder
            if (category != optimizer::CleanerCategory::ThumbnailCache) {
                scanDirectoryRecursive(
                    childPath, canonicalRoot, category, minAgeHours, nowFt, depth + 1, stopToken, out);
            }
            continue;
        }

        const std::string fileNameUtf8 = wideToUtf8(fd.cFileName);
        if (!optimizer::isAllowedCleanerFileName(category, fileNameUtf8)) {
            continue;
        }

        const uint64_t lastWrite = fileTimeToU64(fd.ftLastWriteTime);
        if (!optimizer::isOlderThanMinAge(lastWrite, nowFt, minAgeHours)) {
            ++out.skippedRecentCount;
            continue;
        }

        std::string canonicalFile;
        bool wasReparse = false;
        bool wasPlaceholder = false;
        if (!canonicalizeNonReparsePath(childPath, false, canonicalFile, wasReparse, wasPlaceholder)) {
            if (wasReparse) ++out.skippedReparseCount;
            else if (wasPlaceholder) ++out.skippedPlaceholderCount;
            continue;
        }

        if (!optimizer::isCanonicalPathWithinRoot(canonicalRoot, canonicalFile)) {
            ++out.skippedOutsideRootCount;
            continue;
        }

        ULARGE_INTEGER sz{};
        sz.LowPart = fd.nFileSizeLow;
        sz.HighPart = fd.nFileSizeHigh;

        optimizer::CleanerCandidate cand;
        cand.category = category;
        cand.canonicalRoot = canonicalRoot;
        cand.canonicalPath = std::move(canonicalFile);
        cand.fileName = fileNameUtf8;
        cand.sizeBytes = sz.QuadPart;
        cand.lastWriteTimeFileTime = lastWrite;
        cand.isReparsePoint = false;
        cand.isPlaceholder = false;
        out.candidates.push_back(std::move(cand));
    } while (FindNextFileW(hFind, &fd) != 0);

    FindClose(hFind);
}

} // namespace

Result<optimizer::CategoryScanResult> TempCleanerWin32::scanCategory(
    optimizer::CleanerCategory category,
    uint32_t minAgeHours,
    std::stop_token stopToken) {
    optimizer::CategoryScanResult combined;
    combined.category = category;

    const auto dirs = resolveCategoryDirectories(category);
    const uint64_t nowFt = nowUtcFileTimeWin32();

    for (const auto& dir : dirs) {
        if (stopToken.stop_requested()) {
            return Result<optimizer::CategoryScanResult>::err(Error{
                ErrorCode::Cancelled,
                "Cleaner scan cancelled",
                0,
                "win32.cleaner.scan.cancelled"});
        }
        std::string canonicalRoot;
        bool wasReparse = false;
        bool wasPlaceholder = false;
        if (!canonicalizeNonReparsePath(dir, true, canonicalRoot, wasReparse, wasPlaceholder)) {
            if (wasReparse) ++combined.skippedReparseCount;
            continue;
        }
        if (combined.canonicalRoot.empty()) {
            combined.canonicalRoot = canonicalRoot;
        }
        scanDirectoryRecursive(dir, canonicalRoot, category, minAgeHours, nowFt, 0, stopToken, combined);
    }

    return Result<optimizer::CategoryScanResult>::ok(std::move(combined));
}

Result<optimizer::CleanerDeleteOutcome> TempCleanerWin32::deleteFileSafe(
    const optimizer::CleanerCandidate& candidate,
    bool useRecycleBin) {
    if (!optimizer::isCanonicalPathWithinRoot(candidate.canonicalRoot, candidate.canonicalPath)
        || !optimizer::isAllowedCleanerFileName(candidate.category, candidate.fileName)) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    const std::wstring widePath = utf8ToWide(candidate.canonicalPath);
    if (widePath.empty()) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    // TOCTOU-safe re-verification immediately prior to delete:
    // re-open with FILE_FLAG_OPEN_REPARSE_POINT, verify not reparse/placeholder/dir,
    // verify GetFinalPathNameByHandleW is still inside canonicalRoot, and verify
    // lastWriteTimeFileTime matches the scanned candidate.
    HANDLE h = CreateFileW(
        widePath.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::MissingSkipped);
        }
        if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION || err == ERROR_ACCESS_DENIED) {
            return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::LockedSkipped);
        }
        return Result<optimizer::CleanerDeleteOutcome>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to open temp file for TOCTOU verification",
            static_cast<uint32_t>(err),
            "win32.cleaner.delete.open"});
    }

    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) {
        CloseHandle(h);
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0
        || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
        || (info.dwFileAttributes & kPlaceholderMask) != 0) {
        CloseHandle(h);
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    const uint64_t liveWrite = fileTimeToU64(info.ftLastWriteTime);
    if (liveWrite != candidate.lastWriteTimeFileTime) {
        // File was modified/replaced between Dry-Run and Execute (TOCTOU guard)
        CloseHandle(h);
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    const DWORD needed = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
    std::wstring finalBuf(static_cast<size_t>(needed) + 1u, L'\0');
    const DWORD written = needed > 0
        ? GetFinalPathNameByHandleW(h, finalBuf.data(), needed + 1u, FILE_NAME_NORMALIZED)
        : 0u;
    CloseHandle(h);

    if (written == 0) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }
    finalBuf.resize(written);
    const std::string liveCanonical = wideToUtf8(stripExtendedPathPrefix(std::move(finalBuf)));
    if (!optimizer::isCanonicalPathWithinRoot(candidate.canonicalRoot, liveCanonical)) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::SecurityBlocked);
    }

    if (useRecycleBin) {
        std::wstring doubleNull = utf8ToWide(liveCanonical);
        doubleNull.push_back(L'\0');
        doubleNull.push_back(L'\0');

        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = doubleNull.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
        const int shRes = SHFileOperationW(&op);
        if (shRes == 0 && !op.fAnyOperationsAborted) {
            return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::Deleted);
        }
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::LockedSkipped);
    }

    if (DeleteFileW(utf8ToWide(liveCanonical).c_str()) != 0) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::Deleted);
    }
    const DWORD delErr = GetLastError();
    if (delErr == ERROR_FILE_NOT_FOUND || delErr == ERROR_PATH_NOT_FOUND) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::MissingSkipped);
    }
    if (delErr == ERROR_SHARING_VIOLATION || delErr == ERROR_LOCK_VIOLATION || delErr == ERROR_ACCESS_DENIED) {
        return Result<optimizer::CleanerDeleteOutcome>::ok(optimizer::CleanerDeleteOutcome::LockedSkipped);
    }
    return Result<optimizer::CleanerDeleteOutcome>::err(Error{
        ErrorCode::SystemApiFailed,
        "DeleteFileW failed on temp candidate",
        static_cast<uint32_t>(delErr),
        "win32.cleaner.delete.win32"});
}

Result<optimizer::WindowsTempPurgeResult> TempCleanerWin32::purgeWindowsTemp(
    uint32_t minAgeHours,
    bool dryRun,
    std::stop_token stopToken) {
    if (minAgeHours < optimizer::CleanerService::kMinAgeHoursFloor
        || minAgeHours > optimizer::CleanerService::kMaxAgeHoursCeiling) {
        return Result<optimizer::WindowsTempPurgeResult>::err(Error{
            ErrorCode::InvalidArgument,
            "minAgeHours out of allowed range [24, 8760]",
            0,
            "win32.cleaner.win_temp.age"});
    }

    auto scanRes = scanCategory(optimizer::CleanerCategory::WindowsTemp, minAgeHours, stopToken);
    if (!scanRes.hasValue()) {
        return Result<optimizer::WindowsTempPurgeResult>::err(scanRes.error());
    }

    const auto& scanned = scanRes.value();
    optimizer::WindowsTempPurgeResult out;
    out.dryRun = dryRun;
    out.candidateCount = scanned.candidates.size();
    out.skippedReparseCount = scanned.skippedReparseCount;
    out.skippedRecentCount = scanned.skippedRecentCount;
    for (const auto& c : scanned.candidates) {
        out.candidateBytes += c.sizeBytes;
    }

    if (dryRun) {
        return Result<optimizer::WindowsTempPurgeResult>::ok(out);
    }

    for (const auto& c : scanned.candidates) {
        if (stopToken.stop_requested()) {
            out.partialSuccess = true;
            break;
        }
        auto delRes = deleteFileSafe(c, false);
        if (!delRes.hasValue()) {
            ++out.lockedSkippedCount;
            out.partialSuccess = true;
            continue;
        }
        if (delRes.value() == optimizer::CleanerDeleteOutcome::Deleted) {
            ++out.deletedCount;
            out.deletedBytes += c.sizeBytes;
        } else if (delRes.value() == optimizer::CleanerDeleteOutcome::LockedSkipped
                   || delRes.value() == optimizer::CleanerDeleteOutcome::SecurityBlocked) {
            ++out.lockedSkippedCount;
            out.partialSuccess = true;
        }
    }

    return Result<optimizer::WindowsTempPurgeResult>::ok(out);
}

bool TempCleanerWin32::pathExists(std::string_view canonicalPath) const {
    const std::wstring w = utf8ToWide(canonicalPath);
    if (w.empty()) {
        return false;
    }
    return GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
}

uint64_t TempCleanerWin32::currentUtcFileTime() const noexcept {
    return nowUtcFileTimeWin32();
}

Result<optimizer::CategoryScanResult> TempCleanerWin32::scanExplicitDirectoryForTest(
    std::wstring_view dirPath,
    optimizer::CleanerCategory category,
    uint32_t minAgeHours,
    std::stop_token stopToken) {
    optimizer::CategoryScanResult result;
    result.category = category;

    std::string canonicalRoot;
    bool wasReparse = false;
    bool wasPlaceholder = false;
    if (!canonicalizeNonReparsePath(dirPath, true, canonicalRoot, wasReparse, wasPlaceholder)) {
        return Result<optimizer::CategoryScanResult>::err(Error{
            wasReparse ? ErrorCode::ProtectedTarget : ErrorCode::NotFound,
            wasReparse ? "Target root is a reparse point" : "Test directory not found",
            0,
            "win32.cleaner.test.root"});
    }

    result.canonicalRoot = canonicalRoot;
    const uint64_t nowFt = nowUtcFileTimeWin32();
    scanDirectoryRecursive(std::wstring(dirPath), canonicalRoot, category, minAgeHours, nowFt, 0, stopToken, result);
    return Result<optimizer::CategoryScanResult>::ok(std::move(result));
}

} // namespace lcc::platform::win32
