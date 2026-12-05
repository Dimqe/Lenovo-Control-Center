#include "StorageInfoProvider.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

[[nodiscard]] std::string wideToUtf8(const wchar_t* wstr) {
    if (wstr == nullptr || *wstr == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    (void)WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

[[nodiscard]] std::string driveTypeToString(UINT type) {
    switch (type) {
        case DRIVE_FIXED: return "Fixed";
        case DRIVE_REMOVABLE: return "Removable";
        case DRIVE_REMOTE: return "Network";
        case DRIVE_CDROM: return "Optical";
        case DRIVE_RAMDISK: return "RAM Disk";
        default: return "Unknown";
    }
}

[[nodiscard]] std::vector<hardware::LogicalVolumeInfo> enumerateWin32Volumes() {
    std::vector<hardware::LogicalVolumeInfo> result;

    const DWORD needed = GetLogicalDriveStringsW(0, nullptr);
    if (needed == 0) {
        return result;
    }

    std::vector<wchar_t> buffer(static_cast<size_t>(needed) + 2u, L'\0');
    const DWORD written = GetLogicalDriveStringsW(needed + 1u, buffer.data());
    if (written == 0) {
        return result;
    }

    const wchar_t* ptr = buffer.data();
    while (*ptr != L'\0') {
        const size_t len = wcslen(ptr);
        const UINT dtype = GetDriveTypeW(ptr);
        if (dtype == DRIVE_FIXED || dtype == DRIVE_REMOVABLE) {
            hardware::LogicalVolumeInfo vol;
            vol.rootPath = wideToUtf8(ptr);
            vol.driveType = driveTypeToString(dtype);

            wchar_t labelBuf[MAX_PATH + 1]{};
            wchar_t fsBuf[MAX_PATH + 1]{};
            const BOOL volOk = GetVolumeInformationW(
                ptr,
                labelBuf,
                MAX_PATH,
                nullptr,
                nullptr,
                nullptr,
                fsBuf,
                MAX_PATH);

            ULARGE_INTEGER freeBytesAvail{};
            ULARGE_INTEGER totalBytes{};
            ULARGE_INTEGER totalFreeBytes{};
            const BOOL spaceOk = GetDiskFreeSpaceExW(
                ptr,
                &freeBytesAvail,
                &totalBytes,
                &totalFreeBytes);

            if (volOk && spaceOk) {
                vol.volumeName = wideToUtf8(labelBuf);
                vol.fileSystem = wideToUtf8(fsBuf);
                vol.totalBytes = static_cast<uint64_t>(totalBytes.QuadPart);
                vol.freeBytes = static_cast<uint64_t>(totalFreeBytes.QuadPart);
                vol.accessible = true;
                vol.errorCode = ErrorCode::None;
            } else {
                const DWORD err = GetLastError();
                vol.accessible = false;
                vol.errorCode = (err == ERROR_ACCESS_DENIED)
                    ? ErrorCode::AccessDenied
                    : ErrorCode::SystemApiFailed;
            }
            result.push_back(std::move(vol));
        }
        ptr += len + 1;
    }

    return result;
}

} // namespace

StorageInfoProvider::StorageInfoProvider()
    : enumerator_(&enumerateWin32Volumes) {}

StorageInfoProvider::StorageInfoProvider(VolumeEnumerator customEnumerator)
    : enumerator_(std::move(customEnumerator)) {}

hardware::StorageInventory StorageInfoProvider::readInventory() const {
    hardware::StorageInventory inv;
    if (enumerator_) {
        inv.volumes = enumerator_();
    }
    inv.smartAvailability = SensorAvailability::Unavailable;
    inv.smartUnavailableReason = "Deferred: blocked by unverified Research Spike RS-03";
    return inv;
}

} // namespace lcc::platform::win32
