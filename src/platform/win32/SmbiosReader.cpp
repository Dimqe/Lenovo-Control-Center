#include "SmbiosReader.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace lcc::platform::win32 {

namespace {

constexpr size_t kRawSmbiosHeaderSize = 8;
constexpr size_t kMinStructureHeaderSize = 4;
constexpr uint32_t kRsmbSignature = 0x52534D42u; // 'RSMB'

[[nodiscard]] uint16_t readU16Le(std::span<const uint8_t> data, size_t offset) noexcept {
    if (offset + 2 > data.size()) {
        return 0;
    }
    return static_cast<uint16_t>(
        static_cast<uint16_t>(data[offset])
        | (static_cast<uint16_t>(data[offset + 1]) << 8u));
}

[[nodiscard]] uint32_t readU32Le(std::span<const uint8_t> data, size_t offset) noexcept {
    if (offset + 4 > data.size()) {
        return 0;
    }
    return static_cast<uint32_t>(data[offset])
        | (static_cast<uint32_t>(data[offset + 1]) << 8u)
        | (static_cast<uint32_t>(data[offset + 2]) << 16u)
        | (static_cast<uint32_t>(data[offset + 3]) << 24u);
}

[[nodiscard]] uint64_t readU64Le(std::span<const uint8_t> data, size_t offset) noexcept {
    if (offset + 8 > data.size()) {
        return 0;
    }
    uint64_t out = 0;
    for (size_t i = 0; i < 8; ++i) {
        out |= static_cast<uint64_t>(data[offset + i]) << (i * 8u);
    }
    return out;
}

[[nodiscard]] std::string trimAscii(std::string s) {
    auto isSpace = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

[[nodiscard]] std::string lookupSmbiosString(
    const std::vector<std::string>& strings,
    uint8_t index) {
    if (index == 0 || static_cast<size_t>(index) > strings.size()) {
        return {};
    }
    return strings[static_cast<size_t>(index - 1)];
}

[[nodiscard]] std::string memoryTypeToString(uint8_t code) {
    switch (code) {
        case 0x18: return "DDR3";
        case 0x1A: return "DDR4";
        case 0x1B: return "LPDDR";
        case 0x1C: return "LPDDR2";
        case 0x1D: return "LPDDR3";
        case 0x1E: return "LPDDR4";
        case 0x22: return "DDR5";
        case 0x23: return "LPDDR5";
        case 0x24: return "LPDDR5X";
        case 0x02:
        case 0x00:
        default:
            return "Unknown";
    }
}

[[nodiscard]] std::string formFactorToString(uint8_t code) {
    switch (code) {
        case 0x09: return "DIMM";
        case 0x0D: return "SODIMM";
        case 0x0F: return "Row of chips";
        case 0x0B: return "RIMM";
        case 0x02:
        case 0x00:
        default:
            return "Unknown";
    }
}

} // namespace

Result<hardware::SmbiosSnapshot> SmbiosReader::readSystem() {
    const UINT requiredSize = GetSystemFirmwareTable(kRsmbSignature, 0, nullptr, 0);
    if (requiredSize == 0) {
        const DWORD err = GetLastError();
        return Result<hardware::SmbiosSnapshot>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to query SMBIOS firmware table size.",
            static_cast<uint32_t>(err),
            "GetSystemFirmwareTable('RSMB') size query returned 0"});
    }

    std::vector<uint8_t> buffer(requiredSize);
    const UINT written = GetSystemFirmwareTable(
        kRsmbSignature, 0, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (written == 0 || written > buffer.size()) {
        const DWORD err = GetLastError();
        return Result<hardware::SmbiosSnapshot>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to read SMBIOS firmware table.",
            static_cast<uint32_t>(err),
            "GetSystemFirmwareTable('RSMB') data read failed"});
    }

    return parseRawSmbios(std::span<const uint8_t>(buffer.data(), written));
}

Result<hardware::SmbiosSnapshot> SmbiosReader::parseRawSmbios(
    std::span<const uint8_t> rawBuffer) {
    if (rawBuffer.size() < kRawSmbiosHeaderSize) {
        return Result<hardware::SmbiosSnapshot>::err(Error{
            ErrorCode::InvalidArgument,
            "SMBIOS firmware table is truncated.",
            0,
            "RawSMBIOSData smaller than 8-byte header"});
    }

    hardware::SmbiosSnapshot snap;
    snap.majorVersion = rawBuffer[1];
    snap.minorVersion = rawBuffer[2];

    const uint32_t declaredLength = readU32Le(rawBuffer, 4);
    const size_t availableBytes = rawBuffer.size() - kRawSmbiosHeaderSize;
    const size_t tableLength = std::min<size_t>(declaredLength, availableBytes);
    if (declaredLength > availableBytes) {
        ++snap.malformedStructureCount;
    }

    const std::span<const uint8_t> table = rawBuffer.subspan(kRawSmbiosHeaderSize, tableLength);

    size_t pos = 0;
    while (pos < table.size()) {
        if (pos + kMinStructureHeaderSize > table.size()) {
            ++snap.malformedStructureCount;
            break;
        }

        const uint8_t type = table[pos];
        const uint8_t length = table[pos + 1];

        if (length < kMinStructureHeaderSize || pos + length > table.size()) {
            ++snap.malformedStructureCount;
            break;
        }

        const std::span<const uint8_t> formatted = table.subspan(pos, length);

        // Parse string table immediately following the formatted section (ends with \0\0).
        size_t strPos = pos + length;
        std::vector<std::string> strings;
        bool terminated = false;

        if (strPos + 2 <= table.size() && table[strPos] == 0 && table[strPos + 1] == 0) {
            strPos += 2;
            terminated = true;
        } else {
            while (strPos < table.size()) {
                if (table[strPos] == 0) {
                    ++strPos;
                    terminated = true;
                    break;
                }
                const size_t start = strPos;
                while (strPos < table.size() && table[strPos] != 0) {
                    ++strPos;
                }
                if (strPos >= table.size()) {
                    // Unterminated string at end of table
                    ++snap.malformedStructureCount;
                    break;
                }
                strings.push_back(trimAscii(std::string(
                    reinterpret_cast<const char*>(table.data() + start),
                    strPos - start)));
                ++strPos; // skip single NUL terminator
            }
        }

        if (!terminated) {
            break;
        }

        ++snap.parsedStructureCount;

        if (type == 127) {
            // End-of-table marker
            break;
        }

        if (type == 0) {
            // Type 0: BIOS Information
            if (formatted.size() > 0x04) snap.bios.vendor = lookupSmbiosString(strings, formatted[0x04]);
            if (formatted.size() > 0x05) snap.bios.version = lookupSmbiosString(strings, formatted[0x05]);
            if (formatted.size() > 0x08) snap.bios.releaseDate = lookupSmbiosString(strings, formatted[0x08]);
        } else if (type == 1) {
            // Type 1: System Information
            if (formatted.size() > 0x04) snap.system.manufacturer = lookupSmbiosString(strings, formatted[0x04]);
            if (formatted.size() > 0x05) snap.system.productName = lookupSmbiosString(strings, formatted[0x05]);
            if (formatted.size() > 0x06) snap.system.version = lookupSmbiosString(strings, formatted[0x06]);
            if (formatted.size() > 0x07) snap.system.serialNumber = lookupSmbiosString(strings, formatted[0x07]);
            if (formatted.size() > 0x19) snap.system.skuNumber = lookupSmbiosString(strings, formatted[0x19]);
            if (formatted.size() > 0x1A) snap.system.family = lookupSmbiosString(strings, formatted[0x1A]);
        } else if (type == 2) {
            // Type 2: Baseboard Information
            if (formatted.size() > 0x04) snap.baseboard.manufacturer = lookupSmbiosString(strings, formatted[0x04]);
            if (formatted.size() > 0x05) snap.baseboard.product = lookupSmbiosString(strings, formatted[0x05]);
            if (formatted.size() > 0x06) snap.baseboard.version = lookupSmbiosString(strings, formatted[0x06]);
            if (formatted.size() > 0x07) snap.baseboard.serialNumber = lookupSmbiosString(strings, formatted[0x07]);
        } else if (type == 16) {
            // Type 16: Physical Memory Array
            hardware::MemoryArrayInfo arr;
            if (formatted.size() >= 0x0F) {
                const uint32_t maxCapKb = readU32Le(formatted, 0x07);
                if (maxCapKb == 0x80000000u && formatted.size() >= 0x17) {
                    arr.maxCapacityBytes = readU64Le(formatted, 0x0F);
                } else {
                    arr.maxCapacityBytes = static_cast<uint64_t>(maxCapKb) * 1024ULL;
                }
                arr.numberOfDevices = readU16Le(formatted, 0x0D);
                snap.memoryArrays.push_back(arr);
            }
        } else if (type == 17) {
            // Type 17: Memory Device (static BIOS firmware snapshot)
            hardware::MemoryDeviceInfo dev;
            if (formatted.size() >= 0x0E) {
                const uint16_t rawSize = readU16Le(formatted, 0x0C);
                if (rawSize == 0 || rawSize == 0xFFFFu) {
                    dev.populated = false;
                    dev.sizeBytes = 0;
                } else if (rawSize == 0x7FFFu && formatted.size() >= 0x20) {
                    const uint32_t extMib = readU32Le(formatted, 0x1C) & 0x7FFFFFFFu;
                    dev.sizeBytes = static_cast<uint64_t>(extMib) * 1024ULL * 1024ULL;
                    dev.populated = (dev.sizeBytes > 0);
                } else if ((rawSize & 0x8000u) != 0) {
                    dev.sizeBytes = static_cast<uint64_t>(rawSize & 0x7FFFu) * 1024ULL;
                    dev.populated = (dev.sizeBytes > 0);
                } else {
                    dev.sizeBytes = static_cast<uint64_t>(rawSize) * 1024ULL * 1024ULL;
                    dev.populated = (dev.sizeBytes > 0);
                }
            }

            if (formatted.size() > 0x0E) dev.formFactor = formFactorToString(formatted[0x0E]);
            if (formatted.size() > 0x10) dev.deviceLocator = lookupSmbiosString(strings, formatted[0x10]);
            if (formatted.size() > 0x11) dev.bankLocator = lookupSmbiosString(strings, formatted[0x11]);
            if (formatted.size() > 0x12) dev.memoryType = memoryTypeToString(formatted[0x12]);

            // Nominal rated Speed (offset 0x15, extended at 0x54 if 0xFFFF)
            if (formatted.size() >= 0x17) {
                const uint16_t spd = readU16Le(formatted, 0x15);
                if (spd == 0xFFFFu && formatted.size() >= 0x58) {
                    const uint32_t extSpd = readU32Le(formatted, 0x54);
                    if (extSpd > 0) dev.speedMTs = extSpd;
                } else if (spd > 0 && spd != 0xFFFFu) {
                    dev.speedMTs = spd;
                }
            }

            if (formatted.size() > 0x17) dev.manufacturer = lookupSmbiosString(strings, formatted[0x17]);
            if (formatted.size() > 0x18) dev.serialNumber = lookupSmbiosString(strings, formatted[0x18]);
            if (formatted.size() > 0x1A) dev.partNumber = lookupSmbiosString(strings, formatted[0x1A]);

            // Configured Memory Speed (offset 0x20, extended at 0x58 if 0xFFFF)
            if (formatted.size() >= 0x22) {
                const uint16_t cfgSpd = readU16Le(formatted, 0x20);
                if (cfgSpd == 0xFFFFu && formatted.size() >= 0x5C) {
                    const uint32_t extCfgSpd = readU32Le(formatted, 0x58);
                    if (extCfgSpd > 0) dev.configuredSpeedMTs = extCfgSpd;
                } else if (cfgSpd > 0 && cfgSpd != 0xFFFFu) {
                    dev.configuredSpeedMTs = cfgSpd;
                }
            }

            // Configured Voltage in mV (offset 0x26; 0 -> unknown / omitted on LPDDR5)
            if (formatted.size() >= 0x28) {
                const uint16_t mv = readU16Le(formatted, 0x26);
                if (mv > 0) {
                    dev.configuredVoltageMv = mv;
                }
            }

            snap.memoryDevices.push_back(std::move(dev));
        }

        pos = strPos;
    }

    return Result<hardware::SmbiosSnapshot>::ok(std::move(snap));
}

} // namespace lcc::platform::win32
