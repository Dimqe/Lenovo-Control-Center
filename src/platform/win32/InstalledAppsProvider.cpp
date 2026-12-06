#include "InstalledAppsProvider.hpp"
#include "FuzzyFrecencyRanker.hpp"

#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

using Microsoft::WRL::ComPtr;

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

bool canonicalizeVerifiedFile(
    std::wstring_view rawPath,
    std::wstring& outCanonicalW,
    std::string& outCanonicalUtf8) {
    outCanonicalW.clear();
    outCanonicalUtf8.clear();
    if (rawPath.empty()) {
        return false;
    }

    const std::wstring pathStr(rawPath);
    HANDLE h = CreateFileW(
        pathStr.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(h, &info);
    if (!ok ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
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

std::vector<std::filesystem::path> resolveStartMenuDirs() {
    std::vector<std::filesystem::path> dirs;
    const KNOWNFOLDERID folderIds[] = {FOLDERID_CommonPrograms, FOLDERID_Programs};
    for (const auto& fid : folderIds) {
        PWSTR raw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(fid, KF_FLAG_DEFAULT, nullptr, &raw)) && raw != nullptr) {
            dirs.emplace_back(raw);
            CoTaskMemFree(raw);
        }
    }
    return dirs;
}

bool isUninstallerName(std::string_view titleOrFileLower) noexcept {
    return titleOrFileLower.find("uninstall") != std::string_view::npos ||
           titleOrFileLower.find("unins000") != std::string_view::npos;
}

bool resolveShortcutLnk(
    const std::wstring& lnkPath,
    std::wstring& outTargetW,
    std::wstring& outArgsW) {
    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shellLink));
    if (FAILED(hr) || !shellLink) {
        return false;
    }

    ComPtr<IPersistFile> persistFile;
    hr = shellLink.As(&persistFile);
    if (FAILED(hr) || !persistFile) {
        return false;
    }

    hr = persistFile->Load(lnkPath.c_str(), STGM_READ);
    if (FAILED(hr)) {
        return false;
    }

    wchar_t targetBuf[MAX_PATH * 2] = {};
    hr = shellLink->GetPath(targetBuf, static_cast<int>(std::size(targetBuf)), nullptr, SLGP_RAWPATH);
    if (FAILED(hr) || targetBuf[0] == L'\0') {
        return false;
    }

    wchar_t expandedBuf[MAX_PATH * 4] = {};
    const DWORD expLen = ExpandEnvironmentStringsW(targetBuf, expandedBuf, static_cast<DWORD>(std::size(expandedBuf)));
    outTargetW = (expLen > 0 && expLen < std::size(expandedBuf)) ? std::wstring(expandedBuf) : std::wstring(targetBuf);

    wchar_t argsBuf[1024] = {};
    if (SUCCEEDED(shellLink->GetArguments(argsBuf, static_cast<int>(std::size(argsBuf))))) {
        outArgsW = argsBuf;
    }
    return !outTargetW.empty();
}

void scanStartMenuRecursive(
    const std::wstring& dirPath,
    int depth,
    std::stop_token stopToken,
    std::unordered_set<std::string>& seenTargetsLower,
    std::vector<LauncherItem>& out) {
    if (stopToken.stop_requested() || depth > 6) {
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
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (fd.dwFileAttributes & kPlaceholderMask) != 0) {
            continue;
        }

        const std::wstring childPath = dirPath + L"\\" + fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            scanStartMenuRecursive(childPath, depth + 1, stopToken, seenTargetsLower, out);
            continue;
        }

        const std::string fileNameUtf8 = wideToUtf8(fd.cFileName);
        const std::string fileNameLower = launcher::toLowerAscii(fileNameUtf8);
        if (!fileNameLower.ends_with(".lnk") || isUninstallerName(fileNameLower)) {
            continue;
        }

        std::wstring targetRawW;
        std::wstring argsW;
        if (!resolveShortcutLnk(childPath, targetRawW, argsW)) {
            continue;
        }

        std::wstring canonicalW;
        std::string canonicalUtf8;
        if (!canonicalizeVerifiedFile(targetRawW, canonicalW, canonicalUtf8)) {
            continue; // Deleted/broken target or reparse-point escape
        }
        if (!InstalledAppsProvider::isSafeAppExecutablePath(canonicalUtf8)) {
            continue;
        }

        const std::string dedupeKey = launcher::toLowerAscii(canonicalUtf8);
        if (!seenTargetsLower.insert(dedupeKey).second) {
            continue;
        }

        std::string displayTitle = fileNameUtf8;
        if (displayTitle.size() > 4u) {
            displayTitle.resize(displayTitle.size() - 4u); // strip ".lnk"
        }

        LauncherItem item;
        item.id = "app:" + dedupeKey;
        item.kind = LauncherItemKind::Application;
        item.title = std::move(displayTitle);
        item.subtitle = canonicalUtf8;
        item.executableOrUri = canonicalUtf8;
        item.arguments = wideToUtf8(argsW);
        item.iconCacheKey = canonicalUtf8;
        item.supportsElevation = true;
        out.push_back(std::move(item));
    } while (FindNextFileW(hFind, &fd) != 0);

    FindClose(hFind);
}

} // namespace

bool InstalledAppsProvider::isSafeAppExecutablePath(std::string_view pathUtf8) noexcept {
    if (pathUtf8.empty() || pathUtf8.size() > 1024u || pathUtf8.find("..") != std::string_view::npos) {
        return false;
    }
    for (unsigned char c : pathUtf8) {
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    const std::string lower = launcher::toLowerAscii(pathUtf8);
    if (!lower.ends_with(".exe")) {
        return false;
    }

    const size_t slash = lower.find_last_of("\\/");
    const std::string_view base = (slash == std::string::npos)
        ? std::string_view(lower)
        : std::string_view(lower).substr(slash + 1u);

    if (isUninstallerName(base)) {
        return false;
    }

    static constexpr std::string_view kBlocked[] = {
        "cmd.exe", "powershell.exe", "pwsh.exe",
        "wscript.exe", "cscript.exe", "mshta.exe",
        "rundll32.exe", "regsvr32.exe", "certutil.exe",
    };
    for (std::string_view b : kBlocked) {
        if (base == b) {
            return false;
        }
    }
    return true;
}

InstalledAppsProvider::InstalledAppsProvider(
    std::shared_ptr<ShellIconCache> iconCache,
    std::vector<std::filesystem::path> overrideScanDirs)
    : iconCache_(std::move(iconCache))
    , overrideScanDirs_(std::move(overrideScanDirs)) {}

std::string InstalledAppsProvider::providerId() const {
    return std::string(kProviderId);
}

Result<std::vector<LauncherItem>> InstalledAppsProvider::collectItems(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<LauncherItem>>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Installed apps indexing cancelled.",
            .win32Error = 0,
            .context = "InstalledAppsProvider::collectItems",
        });
    }

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool comInit = SUCCEEDED(hrCom);
    struct ComGuard {
        bool active{false};
        ~ComGuard() {
            if (active) {
                CoUninitialize();
            }
        }
    } comGuard{comInit};

    const auto scanDirs = overrideScanDirs_.empty() ? resolveStartMenuDirs() : overrideScanDirs_;
    std::vector<LauncherItem> items;
    std::unordered_set<std::string> seenTargetsLower;

    for (const auto& dir : scanDirs) {
        if (stopToken.stop_requested()) {
            return Result<std::vector<LauncherItem>>::err(Error{
                .code = ErrorCode::Cancelled,
                .message = "Installed apps indexing cancelled.",
                .win32Error = 0,
                .context = "InstalledAppsProvider::collectItems",
            });
        }
        scanStartMenuRecursive(dir.wstring(), 0, stopToken, seenTargetsLower, items);
    }

    return Result<std::vector<LauncherItem>>::ok(std::move(items));
}

Result<void> InstalledAppsProvider::launchExecutable(
    std::string_view executablePath,
    std::string_view arguments,
    bool runElevated) {
    if (!isSafeAppExecutablePath(executablePath)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Executable path is blocked or invalid.",
            .win32Error = 0,
            .context = "InstalledAppsProvider::launchExecutable",
        });
    }
    if (arguments.find_first_of("&|<>`") != std::string_view::npos) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Launch arguments contain disallowed shell metacharacters.",
            .win32Error = 0,
            .context = "InstalledAppsProvider::launchExecutable",
        });
    }

    const std::wstring rawW = utf8ToWide(executablePath);
    std::wstring canonicalW;
    std::string canonicalUtf8;
    if (!canonicalizeVerifiedFile(rawW, canonicalW, canonicalUtf8)) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Target executable no longer exists or is a reparse point.",
            .win32Error = GetLastError(),
            .context = "InstalledAppsProvider::launchExecutable",
        });
    }
    if (!isSafeAppExecutablePath(canonicalUtf8)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Canonical executable target is blocked by security policy.",
            .win32Error = 0,
            .context = "InstalledAppsProvider::launchExecutable",
        });
    }

    const std::wstring argsW = utf8ToWide(arguments);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = runElevated ? L"runas" : L"open";
    sei.lpFile = canonicalW.c_str();
    sei.lpParameters = argsW.empty() ? nullptr : argsW.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            .code = (err == ERROR_CANCELLED) ? ErrorCode::ElevationCancelled : ErrorCode::SystemApiFailed,
            .message = (err == ERROR_CANCELLED)
                ? "UAC elevation was cancelled by the user."
                : "Failed to launch application.",
            .win32Error = err,
            .context = "InstalledAppsProvider::launchExecutable",
        });
    }
    return Result<void>::ok();
}

Result<void> InstalledAppsProvider::executeItem(const LauncherItem& item, bool runElevated) {
    return launchExecutable(item.executableOrUri, item.arguments, runElevated);
}

} // namespace lcc::platform::win32
