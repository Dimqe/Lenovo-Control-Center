#include "AppxAdapter.hpp"

#include <windows.h>
#include <roapi.h>
#include <shellapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <windows.management.deployment.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

using Microsoft::WRL::ComPtr;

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

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

std::wstring queryRegString(HKEY hKey, const wchar_t* valueName) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t)) {
        return {};
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(
            hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    if (type == REG_EXPAND_SZ && !buf.empty()) {
        const DWORD expandedLen = ExpandEnvironmentStringsW(buf.c_str(), nullptr, 0);
        if (expandedLen > 0 && expandedLen < 32768u) {
            std::wstring expanded(expandedLen, L'\0');
            if (ExpandEnvironmentStringsW(buf.c_str(), expanded.data(), expandedLen) > 0) {
                while (!expanded.empty() && expanded.back() == L'\0') {
                    expanded.pop_back();
                }
                return expanded;
            }
        }
    }
    return buf;
}

DWORD queryRegDword(HKEY hKey, const wchar_t* valueName, DWORD fallback = 0) {
    DWORD type = 0;
    DWORD val = fallback;
    DWORD bytes = sizeof(val);
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &bytes) == ERROR_SUCCESS &&
        type == REG_DWORD) {
        return val;
    }
    return fallback;
}

void enumerateWin32UninstallHive(
    HKEY rootHive,
    const wchar_t* subKey,
    bool requiresElevation,
    std::unordered_set<std::string>& seenIds,
    std::vector<optimizer::InstalledSoftwareItem>& out) {
    HKEY hRoot = nullptr;
    if (RegOpenKeyExW(rootHive, subKey, 0, KEY_READ | KEY_WOW64_64KEY, &hRoot) != ERROR_SUCCESS) {
        return;
    }

    DWORD subKeyCount = 0;
    DWORD maxSubKeyLen = 0;
    if (RegQueryInfoKeyW(
            hRoot, nullptr, nullptr, nullptr, &subKeyCount, &maxSubKeyLen,
            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
        RegCloseKey(hRoot);
        return;
    }

    std::wstring nameBuf(static_cast<size_t>(maxSubKeyLen) + 2u, L'\0');
    for (DWORD i = 0; i < subKeyCount; ++i) {
        DWORD nameLen = maxSubKeyLen + 1u;
        if (RegEnumKeyExW(hRoot, i, nameBuf.data(), &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            continue;
        }
        const std::wstring keyName(nameBuf.data(), nameLen);

        HKEY hEntry = nullptr;
        if (RegOpenKeyExW(hRoot, keyName.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &hEntry) != ERROR_SUCCESS) {
            continue;
        }

        const DWORD sysComp = queryRegDword(hEntry, L"SystemComponent", 0);
        const std::wstring parentKey = queryRegString(hEntry, L"ParentKeyName");
        const std::wstring displayNameW = queryRegString(hEntry, L"DisplayName");

        if (sysComp == 0 && parentKey.empty() && !displayNameW.empty()) {
            const std::wstring publisherW = queryRegString(hEntry, L"Publisher");
            const std::wstring versionW = queryRegString(hEntry, L"DisplayVersion");
            std::wstring uninstallW = queryRegString(hEntry, L"UninstallString");

            const std::string keyUtf8 = wideToUtf8(keyName);
            const std::string id = "win32:" + (requiresElevation ? std::string("hklm:") : std::string("hkcu:")) + keyUtf8;
            if (seenIds.insert(id).second) {
                optimizer::InstalledSoftwareItem item;
                item.id = id;
                item.kind = optimizer::SoftwareKind::Win32Uninstall;
                item.displayName = wideToUtf8(displayNameW);
                item.publisher = wideToUtf8(publisherW);
                item.version = wideToUtf8(versionW);
                item.packageName = keyUtf8;
                item.uninstallCommand = wideToUtf8(uninstallW);
                item.requiresElevation = requiresElevation;
                out.push_back(std::move(item));
            }
        }
        RegCloseKey(hEntry);
    }

    RegCloseKey(hRoot);
}

void enumerateUserAppxPackages(
    std::unordered_set<std::string>& seenIds,
    std::vector<optimizer::InstalledSoftwareItem>& out) {
    // Read-only current-user AppX repository registry key (works under asInvoker with zero WinRT init cost).
    constexpr const wchar_t* kAppxRepoKey =
        L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages";

    HKEY hRoot = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAppxRepoKey, 0, KEY_READ, &hRoot) != ERROR_SUCCESS) {
        return;
    }

    DWORD subKeyCount = 0;
    DWORD maxSubKeyLen = 0;
    if (RegQueryInfoKeyW(
            hRoot, nullptr, nullptr, nullptr, &subKeyCount, &maxSubKeyLen,
            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
        RegCloseKey(hRoot);
        return;
    }

    std::wstring nameBuf(static_cast<size_t>(maxSubKeyLen) + 2u, L'\0');
    for (DWORD i = 0; i < subKeyCount; ++i) {
        DWORD nameLen = maxSubKeyLen + 1u;
        if (RegEnumKeyExW(hRoot, i, nameBuf.data(), &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            continue;
        }
        const std::wstring fullNameW(nameBuf.data(), nameLen);
        const std::string fullNameUtf8 = wideToUtf8(fullNameW);
        if (!optimizer::isValidAppXPackageFullName(fullNameUtf8)) {
            continue;
        }

        // PackageFullName format: <PackageName>_<Version>_<Arch>_<ResourceId>_<PublisherId>
        std::string shortName = fullNameUtf8;
        std::string version;
        const size_t firstSep = fullNameUtf8.find('_');
        if (firstSep != std::string::npos) {
            shortName = fullNameUtf8.substr(0, firstSep);
            const size_t secondSep = fullNameUtf8.find('_', firstSep + 1u);
            if (secondSep != std::string::npos) {
                version = fullNameUtf8.substr(firstSep + 1u, secondSep - firstSep - 1u);
            }
        }

        std::string displayName = shortName;
        HKEY hPkg = nullptr;
        if (RegOpenKeyExW(hRoot, fullNameW.c_str(), 0, KEY_READ, &hPkg) == ERROR_SUCCESS) {
            const std::wstring dispW = queryRegString(hPkg, L"DisplayName");
            // Skip indirect PRI resource strings like "@{...}" in favor of clean PackageName.
            if (!dispW.empty() && dispW[0] != L'@') {
                displayName = wideToUtf8(dispW);
            }
            RegCloseKey(hPkg);
        }

        const std::string id = "appx:" + fullNameUtf8;
        if (seenIds.insert(id).second) {
            optimizer::InstalledSoftwareItem item;
            item.id = id;
            item.kind = optimizer::SoftwareKind::AppX;
            item.displayName = std::move(displayName);
            item.publisher = "Microsoft Store / AppX";
            item.version = std::move(version);
            item.packageName = std::move(shortName);
            item.packageFullName = fullNameUtf8;
            item.requiresElevation = false;
            out.push_back(std::move(item));
        }
    }

    RegCloseKey(hRoot);
}

bool isForbiddenShellExecutable(std::string_view exePath) noexcept {
    const std::string lower = toLowerAscii(exePath);
    const size_t slash = lower.find_last_of("\\/");
    const std::string_view base = (slash == std::string::npos)
        ? std::string_view(lower)
        : std::string_view(lower).substr(slash + 1u);

    static constexpr std::string_view kForbidden[] = {
        "cmd.exe", "cmd",
        "powershell.exe", "powershell",
        "pwsh.exe", "pwsh",
        "wscript.exe", "cscript.exe",
        "mshta.exe", "rundll32.exe",
        "regsvr32.exe", "certutil.exe",
    };
    for (std::string_view f : kForbidden) {
        if (base == f) {
            return true;
        }
    }
    return false;
}

Result<void> removeAppxViaWinRtPackageManager(std::string_view packageFullNameUtf8) {
    if (!optimizer::isValidAppXPackageFullName(packageFullNameUtf8)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Malformed AppX package full name.",
            .win32Error = 0,
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    const HRESULT hrRo = RoInitialize(RO_INIT_MULTITHREADED);
    const bool roInitialized = SUCCEEDED(hrRo);
    if (FAILED(hrRo) && hrRo != RPC_E_CHANGED_MODE) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to initialize Windows Runtime for PackageManager.",
            .win32Error = static_cast<uint32_t>(hrRo),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    struct RoGuard {
        bool active{false};
        ~RoGuard() {
            if (active) {
                RoUninitialize();
            }
        }
    } roGuard{roInitialized};

    HSTRING classId = nullptr;
    constexpr const wchar_t* kClassName = RuntimeClass_Windows_Management_Deployment_PackageManager;
    HRESULT hr = WindowsCreateString(kClassName, static_cast<UINT32>(wcslen(kClassName)), &classId);
    if (FAILED(hr)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to allocate WinRT class ID.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    ComPtr<IInspectable> inspectable;
    hr = RoActivateInstance(classId, &inspectable);
    WindowsDeleteString(classId);
    if (FAILED(hr) || !inspectable) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to activate Windows.Management.Deployment.PackageManager.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    ComPtr<ABI::Windows::Management::Deployment::IPackageManager> pkgManager;
    hr = inspectable.As(&pkgManager);
    if (FAILED(hr) || !pkgManager) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to query IPackageManager interface.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    const std::wstring pkgW = utf8ToWide(packageFullNameUtf8);
    HSTRING pkgHStr = nullptr;
    hr = WindowsCreateString(pkgW.c_str(), static_cast<UINT32>(pkgW.size()), &pkgHStr);
    if (FAILED(hr)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to create WinRT HSTRING for AppX package name.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    ComPtr<ABI::Windows::Foundation::IAsyncOperationWithProgress<
        ABI::Windows::Management::Deployment::DeploymentResult*,
        ABI::Windows::Management::Deployment::DeploymentProgress>> asyncOp;
    hr = pkgManager->RemovePackageAsync(pkgHStr, &asyncOp);
    WindowsDeleteString(pkgHStr);
    if (FAILED(hr) || !asyncOp) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "PackageManager::RemovePackageAsync failed to start.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    ComPtr<ABI::Windows::Foundation::IAsyncInfo> asyncInfo;
    hr = asyncOp.As(&asyncInfo);
    if (FAILED(hr) || !asyncInfo) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to query async deployment status.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    ABI::Windows::Foundation::AsyncStatus status = ABI::Windows::Foundation::AsyncStatus::Started;
    while (std::chrono::steady_clock::now() < deadline) {
        hr = asyncInfo->get_Status(&status);
        if (FAILED(hr) || status != ABI::Windows::Foundation::AsyncStatus::Started) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    if (status == ABI::Windows::Foundation::AsyncStatus::Started) {
        (void)asyncInfo->Cancel();
        return Result<void>::err(Error{
            .code = ErrorCode::Timeout,
            .message = "Timed out waiting for AppX package removal.",
            .win32Error = 0,
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    if (status != ABI::Windows::Foundation::AsyncStatus::Completed) {
        HRESULT errCode = E_FAIL;
        (void)asyncInfo->get_ErrorCode(&errCode);
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "AppX package removal did not complete successfully.",
            .win32Error = static_cast<uint32_t>(errCode),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }

    ComPtr<ABI::Windows::Management::Deployment::IDeploymentResult> deployResult;
    hr = asyncOp->GetResults(&deployResult);
    if (FAILED(hr)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to read AppX deployment result.",
            .win32Error = static_cast<uint32_t>(hr),
            .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
        });
    }
    if (deployResult) {
        HRESULT extendedErr = S_OK;
        if (SUCCEEDED(deployResult->get_ExtendedErrorCode(&extendedErr)) && FAILED(extendedErr)) {
            return Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "Windows rejected AppX package removal.",
                .win32Error = static_cast<uint32_t>(extendedErr),
                .context = "AppxAdapter::removeAppxViaWinRtPackageManager",
            });
        }
    }

    return Result<void>::ok();
}

} // namespace

Result<std::pair<std::string, std::string>> AppxAdapter::parseSafeWin32UninstallCommand(
    std::string_view rawCommand) {
    while (!rawCommand.empty() && std::isspace(static_cast<unsigned char>(rawCommand.front())) != 0) {
        rawCommand.remove_prefix(1);
    }
    while (!rawCommand.empty() && std::isspace(static_cast<unsigned char>(rawCommand.back())) != 0) {
        rawCommand.remove_suffix(1);
    }
    if (rawCommand.empty() || rawCommand.size() > 2048u) {
        return Result<std::pair<std::string, std::string>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Uninstall command is empty or exceeds maximum length.",
            .win32Error = 0,
            .context = "AppxAdapter::parseSafeWin32UninstallCommand",
        });
    }
    for (unsigned char c : rawCommand) {
        if (c < 0x20u || c == 0x7Fu) {
            return Result<std::pair<std::string, std::string>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Uninstall command contains invalid control characters.",
                .win32Error = 0,
                .context = "AppxAdapter::parseSafeWin32UninstallCommand",
            });
        }
    }

    // Reject shell chaining metacharacters.
    if (rawCommand.find_first_of("&|<>`") != std::string_view::npos) {
        return Result<std::pair<std::string, std::string>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Uninstall command contains disallowed shell metacharacters.",
            .win32Error = 0,
            .context = "AppxAdapter::parseSafeWin32UninstallCommand",
        });
    }

    std::string exe;
    std::string args;
    if (rawCommand.front() == '"') {
        const size_t closeQuote = rawCommand.find('"', 1);
        if (closeQuote == std::string_view::npos || closeQuote <= 1u) {
            return Result<std::pair<std::string, std::string>>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Malformed quoted executable path in uninstall command.",
                .win32Error = 0,
                .context = "AppxAdapter::parseSafeWin32UninstallCommand",
            });
        }
        exe = std::string(rawCommand.substr(1, closeQuote - 1u));
        std::string_view rest = rawCommand.substr(closeQuote + 1u);
        while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front())) != 0) {
            rest.remove_prefix(1);
        }
        args = std::string(rest);
    } else {
        const size_t space = rawCommand.find(' ');
        if (space == std::string_view::npos) {
            exe = std::string(rawCommand);
        } else {
            exe = std::string(rawCommand.substr(0, space));
            std::string_view rest = rawCommand.substr(space + 1u);
            while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front())) != 0) {
                rest.remove_prefix(1);
            }
            args = std::string(rest);
        }
    }

    if (exe.empty() || exe.find("..") != std::string::npos || isForbiddenShellExecutable(exe)) {
        return Result<std::pair<std::string, std::string>>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Uninstall command references a blocked shell interpreter or traversal path.",
            .win32Error = 0,
            .context = "AppxAdapter::parseSafeWin32UninstallCommand",
        });
    }

    return Result<std::pair<std::string, std::string>>::ok(std::make_pair(std::move(exe), std::move(args)));
}

Result<std::vector<optimizer::InstalledSoftwareItem>> AppxAdapter::enumerateInstalled() const {
    std::vector<optimizer::InstalledSoftwareItem> items;
    std::unordered_set<std::string> seenIds;

    enumerateUserAppxPackages(seenIds, items);
    enumerateWin32UninstallHive(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        false,
        seenIds,
        items);
    enumerateWin32UninstallHive(
        HKEY_LOCAL_MACHINE,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        true,
        seenIds,
        items);
    enumerateWin32UninstallHive(
        HKEY_LOCAL_MACHINE,
        L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        true,
        seenIds,
        items);

    return Result<std::vector<optimizer::InstalledSoftwareItem>>::ok(std::move(items));
}

Result<void> AppxAdapter::removeSoftware(const optimizer::InstalledSoftwareItem& item) {
    if (item.kind == optimizer::SoftwareKind::AppX) {
        return removeAppxViaWinRtPackageManager(item.packageFullName);
    }

    auto parsed = parseSafeWin32UninstallCommand(item.uninstallCommand);
    if (!parsed) {
        return Result<void>::err(parsed.error());
    }

    std::wstring exeW = utf8ToWide(parsed.value().first);
    const std::wstring argsW = utf8ToWide(parsed.value().second);
    if (exeW.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid UTF-8 uninstaller executable path.",
            .win32Error = 0,
            .context = "AppxAdapter::removeSoftware",
        });
    }

    // Resolve bare system binary like "msiexec.exe" explicitly from System32.
    if (exeW.find(L'\\') == std::wstring::npos && exeW.find(L'/') == std::wstring::npos) {
        wchar_t sysDir[MAX_PATH] = {};
        const UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) {
            return Result<void>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "Failed to resolve System32 directory.",
                .win32Error = GetLastError(),
                .context = "AppxAdapter::removeSoftware",
            });
        }
        exeW = std::wstring(sysDir, len) + L"\\" + exeW;
    }

    // Verify uninstaller executable exists and is NOT a reparse point / symlink (TOCTOU guard).
    HANDLE hFile = CreateFileW(
        exeW.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Registered uninstaller executable was not found on disk.",
            .win32Error = GetLastError(),
            .context = "AppxAdapter::removeSoftware",
        });
    }

    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL gotInfo = GetFileInformationByHandle(hFile, &info);
    if (!gotInfo || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(hFile);
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Uninstaller target is a reparse point or invalid file type.",
            .win32Error = 0,
            .context = "AppxAdapter::removeSoftware",
        });
    }

    wchar_t canonicalBuf[MAX_PATH * 4] = {};
    const DWORD finalLen = GetFinalPathNameByHandleW(
        hFile, canonicalBuf, static_cast<DWORD>(std::size(canonicalBuf)), FILE_NAME_NORMALIZED);
    CloseHandle(hFile);
    if (finalLen == 0 || finalLen >= std::size(canonicalBuf)) {
        return Result<void>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "Failed to canonicalize uninstaller executable path.",
            .win32Error = GetLastError(),
            .context = "AppxAdapter::removeSoftware",
        });
    }

    std::wstring canonicalExe(canonicalBuf, finalLen);
    if (canonicalExe.starts_with(L"\\\\?\\")) {
        canonicalExe = canonicalExe.substr(4);
    }

    // Launch vendor uninstaller visibly (never hidden cmd.exe/powershell).
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = item.requiresElevation ? L"runas" : L"open";
    sei.lpFile = canonicalExe.c_str();
    sei.lpParameters = argsW.empty() ? nullptr : argsW.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        const DWORD err = GetLastError();
        return Result<void>::err(Error{
            .code = (err == ERROR_CANCELLED) ? ErrorCode::ElevationCancelled : ErrorCode::SystemApiFailed,
            .message = (err == ERROR_CANCELLED)
                ? "UAC elevation for uninstaller was cancelled by the user."
                : "Failed to launch vendor uninstaller.",
            .win32Error = err,
            .context = "AppxAdapter::removeSoftware",
        });
    }

    if (sei.hProcess != nullptr) {
        CloseHandle(sei.hProcess);
    }
    return Result<void>::ok();
}

} // namespace lcc::platform::win32
