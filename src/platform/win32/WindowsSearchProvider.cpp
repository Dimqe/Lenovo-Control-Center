#include "WindowsSearchProvider.hpp"
#include "FuzzyFrecencyRanker.hpp"
#include "StorageAnalyzerService.hpp"

#include <windows.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>

#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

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

bool canonicalizePathNonReparse(
    std::wstring_view rawPath,
    bool isDirectory,
    std::wstring& outCanonicalW,
    std::string& outCanonicalUtf8) {
    outCanonicalW.clear();
    outCanonicalUtf8.clear();

    const std::wstring pathStr(rawPath);
    HANDLE h = CreateFileW(
        pathStr.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (isDirectory ? FILE_FLAG_BACKUP_SEMANTICS : 0u),
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(h, &info);
    if (!ok ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (info.dwFileAttributes & kPlaceholderMask) != 0) {
        CloseHandle(h);
        return false;
    }

    wchar_t buf[MAX_PATH * 4] = {};
    const DWORD len = GetFinalPathNameByHandleW(h, buf, static_cast<DWORD>(std::size(buf)), FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (len == 0 || len >= std::size(buf)) {
        return false;
    }

    outCanonicalW.assign(buf, len);
    if (outCanonicalW.starts_with(L"\\\\?\\")) {
        outCanonicalW = outCanonicalW.substr(4);
    }
    outCanonicalUtf8 = wideToUtf8(outCanonicalW);
    return !outCanonicalUtf8.empty();
}

bool isSkippedSubdirName(std::string_view nameLower) noexcept {
    return nameLower.empty() || nameLower[0] == '.' ||
           nameLower == "node_modules" || nameLower == "__pycache__" ||
           nameLower == "$recycle.bin" || nameLower == "system volume information";
}

void scanUserFilesRecursive(
    const std::wstring& dirPathW,
    const std::string& canonicalRootUtf8,
    int depth,
    int maxDepth,
    size_t maxItems,
    std::stop_token stopToken,
    std::unordered_set<std::string>& seenLower,
    std::vector<LauncherItem>& out) {
    if (stopToken.stop_requested() || depth > maxDepth || out.size() >= maxItems) {
        return;
    }

    const std::wstring pattern = dirPathW + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (stopToken.stop_requested() || out.size() >= maxItems) {
            break;
        }
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (fd.dwFileAttributes & kPlaceholderMask) != 0 ||
            (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0) {
            continue;
        }

        const std::string nameUtf8 = wideToUtf8(fd.cFileName);
        const std::string nameLower = launcher::toLowerAscii(nameUtf8);
        const std::wstring childPathW = dirPathW + L"\\" + fd.cFileName;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (!isSkippedSubdirName(nameLower) && depth < maxDepth) {
                std::wstring canonDirW;
                std::string canonDirUtf8;
                if (canonicalizePathNonReparse(childPathW, true, canonDirW, canonDirUtf8) &&
                    optimizer::isStoragePathWithinRoot(canonicalRootUtf8, canonDirUtf8) &&
                    !WindowsSearchProvider::isExcludedSystemOrProtectedPath(canonDirUtf8)) {
                    scanUserFilesRecursive(
                        canonDirW, canonicalRootUtf8, depth + 1, maxDepth, maxItems, stopToken, seenLower, out);
                }
            }
            continue;
        }

        if (!WindowsSearchProvider::isSafeUserFileExtension(nameUtf8)) {
            continue;
        }

        const std::string fullUtf8 = wideToUtf8(childPathW);
        if (WindowsSearchProvider::isExcludedSystemOrProtectedPath(fullUtf8)) {
            continue;
        }

        const std::string keyLower = launcher::toLowerAscii(fullUtf8);
        if (!seenLower.insert(keyLower).second) {
            continue;
        }

        LauncherItem item;
        item.id = "file:" + keyLower;
        item.kind = LauncherItemKind::File;
        item.title = nameUtf8;
        item.subtitle = fullUtf8;
        item.executableOrUri = fullUtf8;
        item.iconCacheKey = fullUtf8;
        item.supportsElevation = false;
        out.push_back(std::move(item));
    } while (FindNextFileW(hFind, &fd) != 0);

    FindClose(hFind);
}

} // namespace

bool WindowsSearchProvider::isExcludedSystemOrProtectedPath(std::string_view pathUtf8) noexcept {
    if (pathUtf8.empty() || pathUtf8.find("..") != std::string_view::npos) {
        return true;
    }
    const std::string lower = launcher::toLowerAscii(pathUtf8);
    static constexpr std::string_view kExcluded[] = {
        ":\\windows\\",
        ":\\windows",
        ":\\program files\\",
        ":\\program files (x86)\\",
        ":\\programdata\\",
        "\\system volume information",
        "\\$recycle.bin",
        "\\appdata\\local\\microsoft\\windows\\",
    };
    for (std::string_view ex : kExcluded) {
        if (lower.find(ex) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool WindowsSearchProvider::isSafeUserFileExtension(std::string_view fileNameUtf8) noexcept {
    if (fileNameUtf8.empty()) {
        return false;
    }
    const std::string lower = launcher::toLowerAscii(fileNameUtf8);
    const size_t dot = lower.find_last_of('.');
    if (dot == std::string::npos) {
        return false;
    }
    const std::string_view ext = std::string_view(lower).substr(dot);

    // Block executable/script extensions from auto-launching as user documents.
    static constexpr std::string_view kDangerousExts[] = {
        ".exe", ".com", ".bat", ".cmd", ".ps1", ".psm1",
        ".vbs", ".vbe", ".js", ".jse", ".wsf", ".wsh",
        ".hta", ".scr", ".pif", ".msi", ".msp", ".reg",
        ".dll", ".sys", ".cpl", ".lnk",
    };
    for (std::string_view d : kDangerousExts) {
        if (ext == d) {
            return false;
        }
    }
    return true;
}

WindowsSearchProvider::WindowsSearchProvider(
    std::vector<std::filesystem::path> overrideRoots,
    int maxDepth,
    size_t maxItems)
    : overrideRoots_(std::move(overrideRoots))
    , maxDepth_(maxDepth)
    , maxItems_(maxItems) {}

std::vector<std::filesystem::path> WindowsSearchProvider::resolveActiveRoots() const {
    if (!overrideRoots_.empty()) {
        return overrideRoots_;
    }
    std::vector<std::filesystem::path> roots;
    const KNOWNFOLDERID ids[] = {FOLDERID_Desktop, FOLDERID_Documents, FOLDERID_Downloads};
    for (const auto& fid : ids) {
        PWSTR raw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(fid, KF_FLAG_DEFAULT, nullptr, &raw)) && raw != nullptr) {
            roots.emplace_back(raw);
            CoTaskMemFree(raw);
        }
    }
    return roots;
}

std::string WindowsSearchProvider::providerId() const {
    return std::string(kProviderId);
}

Result<std::vector<LauncherItem>> WindowsSearchProvider::collectItems(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<LauncherItem>>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "File indexing cancelled.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::collectItems",
        });
    }

    const auto roots = resolveActiveRoots();
    std::vector<LauncherItem> out;
    std::unordered_set<std::string> seenLower;

    for (const auto& root : roots) {
        if (stopToken.stop_requested() || out.size() >= maxItems_) {
            break;
        }
        std::wstring canonRootW;
        std::string canonRootUtf8;
        if (!canonicalizePathNonReparse(root.wstring(), true, canonRootW, canonRootUtf8)) {
            continue; // Inaccessible, deleted, or reparse-point root skipped cleanly
        }
        if (isExcludedSystemOrProtectedPath(canonRootUtf8)) {
            continue;
        }
        scanUserFilesRecursive(
            canonRootW, canonRootUtf8, 0, maxDepth_, maxItems_, stopToken, seenLower, out);
    }

    if (stopToken.stop_requested()) {
        return Result<std::vector<LauncherItem>>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "File indexing cancelled.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::collectItems",
        });
    }
    return Result<std::vector<LauncherItem>>::ok(std::move(out));
}

Result<void> WindowsSearchProvider::executeItem(const LauncherItem& item, bool runElevated) {
    if (runElevated) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Elevation is not supported when opening user files.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::executeItem",
        });
    }
    if (item.executableOrUri.empty() || isExcludedSystemOrProtectedPath(item.executableOrUri)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "File path is excluded or protected.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::executeItem",
        });
    }

    const size_t sep = item.executableOrUri.find_last_of("\\/");
    const std::string_view fileName = (sep == std::string::npos)
        ? std::string_view(item.executableOrUri)
        : std::string_view(item.executableOrUri).substr(sep + 1u);
    if (!isSafeUserFileExtension(fileName)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Executable or script file types cannot be opened as user documents.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::executeItem",
        });
    }

    const std::wstring rawW = utf8ToWide(item.executableOrUri);
    std::wstring canonicalW;
    std::string canonicalUtf8;
    if (!canonicalizePathNonReparse(rawW, false, canonicalW, canonicalUtf8)) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "File was deleted, is inaccessible, or is a reparse point / cloud placeholder.",
            .win32Error = GetLastError(),
            .context = "WindowsSearchProvider::executeItem",
        });
    }

    // Verify canonical path remains within one of the allowed roots.
    bool withinAllowedRoot = false;
    for (const auto& root : resolveActiveRoots()) {
        std::wstring canonRootW;
        std::string canonRootUtf8;
        if (canonicalizePathNonReparse(root.wstring(), true, canonRootW, canonRootUtf8) &&
            optimizer::isStoragePathWithinRoot(canonRootUtf8, canonicalUtf8)) {
            withinAllowedRoot = true;
            break;
        }
    }
    if (!withinAllowedRoot) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Canonical file path is outside allowed user search directories.",
            .win32Error = 0,
            .context = "WindowsSearchProvider::executeItem",
        });
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = canonicalW.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to open file with default Windows handler.",
            .win32Error = GetLastError(),
            .context = "WindowsSearchProvider::executeItem",
        });
    }
    return Result<void>::ok();
}

} // namespace lcc::platform::win32
