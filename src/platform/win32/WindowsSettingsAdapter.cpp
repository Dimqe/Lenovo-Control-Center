#include "WindowsSettingsAdapter.hpp"

#include <windows.h>

#include <string>
#include <utility>

namespace lcc::platform::win32 {

namespace {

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

bool hasControlOrTraversal(std::string_view s) noexcept {
    if (s.empty() || s.find("..") != std::string_view::npos) {
        return true;
    }
    for (unsigned char c : s) {
        if (c < 0x20u || c == 0x7Fu) {
            return true;
        }
    }
    return false;
}

HKEY rootKeyForScope(optimizer::SettingScope scope) noexcept {
    return (scope == optimizer::SettingScope::LocalMachine) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

Error mapWin32RegError(LSTATUS status, std::string message, const char* context) {
    ErrorCode code = ErrorCode::SystemApiFailed;
    if (status == ERROR_ACCESS_DENIED) {
        code = ErrorCode::AccessDenied;
    } else if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        code = ErrorCode::NotFound;
    }
    return Error{
        .code = code,
        .message = std::move(message),
        .win32Error = static_cast<uint32_t>(status),
        .context = context,
    };
}

} // namespace

WindowsSettingsAdapter::WindowsSettingsAdapter(std::string hkcuTestPrefix)
    : hkcuTestPrefix_(std::move(hkcuTestPrefix)) {}

Result<std::wstring> WindowsSettingsAdapter::resolveAndValidateSubKey(
    optimizer::SettingScope scope,
    std::string_view subKey,
    const char* context) const {
    if (hasControlOrTraversal(subKey) || optimizer::isForbiddenSecuritySettingTarget(subKey)) {
        return Result<std::wstring>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Registry path is invalid or references a protected Windows security key.",
            .win32Error = 0,
            .context = context,
        });
    }

    std::string effective = std::string(subKey);
    if (scope == optimizer::SettingScope::CurrentUser && !hkcuTestPrefix_.empty()) {
        std::string prefix = hkcuTestPrefix_;
        while (!prefix.empty() && prefix.back() == '\\') {
            prefix.pop_back();
        }
        effective = prefix + "\\" + effective;
    }

    std::wstring wide = utf8ToWide(effective);
    if (wide.empty()) {
        return Result<std::wstring>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Failed to encode registry subkey as UTF-16.",
            .win32Error = 0,
            .context = context,
        });
    }
    return Result<std::wstring>::ok(std::move(wide));
}

Result<optimizer::RegistryDwordState> WindowsSettingsAdapter::readDword(
    optimizer::SettingScope scope,
    std::string_view subKey,
    std::string_view valueName) const {
    if (hasControlOrTraversal(valueName) || optimizer::isForbiddenSecuritySettingTarget(valueName)) {
        return Result<optimizer::RegistryDwordState>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Registry value name is invalid or protected.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::readDword",
        });
    }

    auto subKeyWRes = resolveAndValidateSubKey(scope, subKey, "WindowsSettingsAdapter::readDword");
    if (!subKeyWRes) {
        return Result<optimizer::RegistryDwordState>::err(subKeyWRes.error());
    }
    const std::wstring valueW = utf8ToWide(valueName);
    if (valueW.empty()) {
        return Result<optimizer::RegistryDwordState>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Registry value name is not valid UTF-8.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::readDword",
        });
    }

    HKEY hKey = nullptr;
    const LSTATUS openSt = RegOpenKeyExW(
        rootKeyForScope(scope),
        subKeyWRes.value().c_str(),
        0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY,
        &hKey);
    if (openSt == ERROR_FILE_NOT_FOUND || openSt == ERROR_PATH_NOT_FOUND) {
        return Result<optimizer::RegistryDwordState>::ok(optimizer::RegistryDwordState{false, 0u});
    }
    if (openSt != ERROR_SUCCESS) {
        return Result<optimizer::RegistryDwordState>::err(
            mapWin32RegError(openSt, "Failed to open registry key for reading.", "WindowsSettingsAdapter::readDword"));
    }

    DWORD type = 0;
    DWORD data = 0;
    DWORD dataSize = sizeof(data);
    const LSTATUS querySt = RegQueryValueExW(
        hKey,
        valueW.c_str(),
        nullptr,
        &type,
        reinterpret_cast<LPBYTE>(&data),
        &dataSize);
    RegCloseKey(hKey);

    if (querySt == ERROR_FILE_NOT_FOUND) {
        return Result<optimizer::RegistryDwordState>::ok(optimizer::RegistryDwordState{false, 0u});
    }
    if (querySt != ERROR_SUCCESS) {
        return Result<optimizer::RegistryDwordState>::err(
            mapWin32RegError(querySt, "Failed to query registry DWORD value.", "WindowsSettingsAdapter::readDword"));
    }
    if (type != REG_DWORD || dataSize != sizeof(DWORD)) {
        return Result<optimizer::RegistryDwordState>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Registry value exists with unexpected non-DWORD type.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::readDword",
        });
    }

    return Result<optimizer::RegistryDwordState>::ok(optimizer::RegistryDwordState{
        .exists = true,
        .value = static_cast<uint32_t>(data),
    });
}

Result<void> WindowsSettingsAdapter::writeDword(
    optimizer::SettingScope scope,
    std::string_view subKey,
    std::string_view valueName,
    uint32_t value) {
    if (hasControlOrTraversal(valueName) || optimizer::isForbiddenSecuritySettingTarget(valueName)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Registry value name is invalid or protected.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::writeDword",
        });
    }

    auto subKeyWRes = resolveAndValidateSubKey(scope, subKey, "WindowsSettingsAdapter::writeDword");
    if (!subKeyWRes) {
        return Result<void>::err(subKeyWRes.error());
    }
    const std::wstring valueW = utf8ToWide(valueName);
    if (valueW.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Registry value name is not valid UTF-8.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::writeDword",
        });
    }

    HKEY hKey = nullptr;
    const LSTATUS createSt = RegCreateKeyExW(
        rootKeyForScope(scope),
        subKeyWRes.value().c_str(),
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_WOW64_64KEY,
        nullptr,
        &hKey,
        nullptr);
    if (createSt != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32RegError(createSt, "Failed to open or create registry key for writing.", "WindowsSettingsAdapter::writeDword"));
    }

    const DWORD dwordVal = static_cast<DWORD>(value);
    const LSTATUS setSt = RegSetValueExW(
        hKey,
        valueW.c_str(),
        0,
        REG_DWORD,
        reinterpret_cast<const BYTE*>(&dwordVal),
        sizeof(dwordVal));
    RegCloseKey(hKey);

    if (setSt != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32RegError(setSt, "Failed to write registry DWORD value.", "WindowsSettingsAdapter::writeDword"));
    }
    return Result<void>::ok();
}

Result<void> WindowsSettingsAdapter::deleteValue(
    optimizer::SettingScope scope,
    std::string_view subKey,
    std::string_view valueName) {
    if (hasControlOrTraversal(valueName) || optimizer::isForbiddenSecuritySettingTarget(valueName)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Registry value name is invalid or protected.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::deleteValue",
        });
    }

    auto subKeyWRes = resolveAndValidateSubKey(scope, subKey, "WindowsSettingsAdapter::deleteValue");
    if (!subKeyWRes) {
        return Result<void>::err(subKeyWRes.error());
    }
    const std::wstring valueW = utf8ToWide(valueName);
    if (valueW.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Registry value name is not valid UTF-8.",
            .win32Error = 0,
            .context = "WindowsSettingsAdapter::deleteValue",
        });
    }

    HKEY hKey = nullptr;
    const LSTATUS openSt = RegOpenKeyExW(
        rootKeyForScope(scope),
        subKeyWRes.value().c_str(),
        0,
        KEY_SET_VALUE | KEY_WOW64_64KEY,
        &hKey);
    if (openSt == ERROR_FILE_NOT_FOUND || openSt == ERROR_PATH_NOT_FOUND) {
        return Result<void>::ok();
    }
    if (openSt != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32RegError(openSt, "Failed to open registry key for deletion.", "WindowsSettingsAdapter::deleteValue"));
    }

    const LSTATUS delSt = RegDeleteValueW(hKey, valueW.c_str());
    RegCloseKey(hKey);
    if (delSt == ERROR_FILE_NOT_FOUND || delSt == ERROR_SUCCESS) {
        return Result<void>::ok();
    }
    return Result<void>::err(
        mapWin32RegError(delSt, "Failed to delete registry value during rollback.", "WindowsSettingsAdapter::deleteValue"));
}

} // namespace lcc::platform::win32
