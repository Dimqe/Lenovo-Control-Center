#include "PowerPlanWin32.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <powersetting.h>
#include <powrprof.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace lcc::platform::win32 {

namespace {

std::string wideToUtf8(const wchar_t* wstr, int len = -1) {
    if (!wstr || len == 0 || (len < 0 && *wstr == L'\0')) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, len, out.data(), needed, nullptr, nullptr);
    if (len < 0 && !out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string guidToLowerString(const GUID& g) {
    wchar_t buf[64]{};
    const int n = StringFromGUID2(g, buf, static_cast<int>(std::size(buf)));
    if (n <= 1) {
        return {};
    }
    std::string utf8 = wideToUtf8(buf);
    for (char& c : utf8) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return utf8;
}

bool parseGuidString(std::string_view guidUtf8, GUID& out) {
    const std::wstring w = utf8ToWide(guidUtf8);
    if (w.empty()) {
        return false;
    }
    return SUCCEEDED(CLSIDFromString(w.c_str(), &out));
}

std::string readSchemeFriendlyName(const GUID& schemeGuid) {
    DWORD bufSize = 0;
    const DWORD res1 = PowerReadFriendlyName(nullptr, &schemeGuid, nullptr, nullptr, nullptr, &bufSize);
    if (res1 != ERROR_SUCCESS && res1 != ERROR_MORE_DATA) {
        return {};
    }
    if (bufSize < sizeof(wchar_t)) {
        return {};
    }
    std::vector<UCHAR> bytes(bufSize, 0u);
    if (PowerReadFriendlyName(nullptr, &schemeGuid, nullptr, nullptr, bytes.data(), &bufSize) != ERROR_SUCCESS) {
        return {};
    }
    const auto* wptr = reinterpret_cast<const wchar_t*>(bytes.data());
    const size_t wlen = bufSize / sizeof(wchar_t);
    size_t actualLen = 0;
    while (actualLen < wlen && wptr[actualLen] != L'\0') {
        ++actualLen;
    }
    return wideToUtf8(wptr, static_cast<int>(actualLen));
}

} // namespace

Result<std::vector<automation::PowerPlanInfo>> PowerPlanWin32::listPowerPlans() const {
    GUID* activePtr = nullptr;
    GUID activeGuid{};
    bool hasActive = false;
    if (PowerGetActiveScheme(nullptr, &activePtr) == ERROR_SUCCESS && activePtr != nullptr) {
        activeGuid = *activePtr;
        hasActive = true;
        LocalFree(activePtr);
    }

    std::vector<automation::PowerPlanInfo> plans;
    for (ULONG index = 0;; ++index) {
        GUID schemeGuid{};
        DWORD bufSize = sizeof(GUID);
        const DWORD rc = PowerEnumerate(
            nullptr,
            nullptr,
            nullptr,
            ACCESS_SCHEME,
            index,
            reinterpret_cast<UCHAR*>(&schemeGuid),
            &bufSize);
        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS) {
            return Result<std::vector<automation::PowerPlanInfo>>::err(Error{
                .code = ErrorCode::SystemApiFailed,
                .message = "PowerEnumerate failed while listing Windows power plans.",
                .win32Error = rc,
                .context = "PowerPlanWin32::listPowerPlans",
            });
        }

        automation::PowerPlanInfo info;
        info.guid = guidToLowerString(schemeGuid);
        info.friendlyName = readSchemeFriendlyName(schemeGuid);
        if (info.friendlyName.empty()) {
            info.friendlyName = info.guid;
        }
        info.isActive = hasActive && (IsEqualGUID(schemeGuid, activeGuid) != FALSE);
        plans.push_back(std::move(info));
    }

    return Result<std::vector<automation::PowerPlanInfo>>::ok(std::move(plans));
}

Result<std::string> PowerPlanWin32::activePowerPlanGuid() const {
    GUID* activePtr = nullptr;
    const DWORD rc = PowerGetActiveScheme(nullptr, &activePtr);
    if (rc != ERROR_SUCCESS || activePtr == nullptr) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "PowerGetActiveScheme failed.",
            .win32Error = rc,
            .context = "PowerPlanWin32::activePowerPlanGuid",
        });
    }
    const GUID copy = *activePtr;
    LocalFree(activePtr);
    return Result<std::string>::ok(guidToLowerString(copy));
}

Result<void> PowerPlanWin32::setActivePowerPlan(std::string_view guid) {
    GUID schemeGuid{};
    if (!parseGuidString(guid, schemeGuid)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Invalid power plan GUID string.",
            .win32Error = 0,
            .context = "PowerPlanWin32::setActivePowerPlan",
        });
    }

    const DWORD rc = PowerSetActiveScheme(nullptr, &schemeGuid);
    if (rc != ERROR_SUCCESS) {
        return Result<void>::err(Error{
            .code = (rc == ERROR_ACCESS_DENIED) ? ErrorCode::AccessDenied
                  : (rc == ERROR_FILE_NOT_FOUND) ? ErrorCode::NotFound
                                                 : ErrorCode::SystemApiFailed,
            .message = "PowerSetActiveScheme failed.",
            .win32Error = rc,
            .context = "PowerPlanWin32::setActivePowerPlan",
        });
    }
    return Result<void>::ok();
}

Result<automation::PowerLineState> PowerPlanWin32::readPowerLineState() const {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) {
        return Result<automation::PowerLineState>::err(Error{
            .code = ErrorCode::SystemApiFailed,
            .message = "GetSystemPowerStatus failed.",
            .win32Error = GetLastError(),
            .context = "PowerPlanWin32::readPowerLineState",
        });
    }
    if (sps.ACLineStatus == 1) {
        return Result<automation::PowerLineState>::ok(automation::PowerLineState::AcPluggedIn);
    }
    if (sps.ACLineStatus == 0) {
        return Result<automation::PowerLineState>::ok(automation::PowerLineState::Battery);
    }
    return Result<automation::PowerLineState>::ok(automation::PowerLineState::Unknown);
}

} // namespace lcc::platform::win32
