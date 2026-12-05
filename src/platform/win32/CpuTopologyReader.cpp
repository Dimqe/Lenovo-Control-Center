#include "CpuTopologyReader.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <map>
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
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] std::string readRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName) {
    DWORD sizeBytes = 0;
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, nullptr, nullptr, &sizeBytes) != ERROR_SUCCESS
        || sizeBytes < sizeof(wchar_t)) {
        return {};
    }
    std::vector<wchar_t> buf(sizeBytes / sizeof(wchar_t) + 1u, L'\0');
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, nullptr, buf.data(), &sizeBytes) != ERROR_SUCCESS) {
        return {};
    }
    return wideToUtf8(buf.data());
}

[[nodiscard]] uint32_t readRegDword(HKEY root, const wchar_t* subKey, const wchar_t* valueName) noexcept {
    DWORD val = 0;
    DWORD sizeBytes = sizeof(val);
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_DWORD, nullptr, &val, &sizeBytes) != ERROR_SUCCESS) {
        return 0;
    }
    return static_cast<uint32_t>(val);
}

[[nodiscard]] std::string cacheTypeToString(PROCESSOR_CACHE_TYPE t) {
    switch (t) {
        case CacheUnified: return "Unified";
        case CacheInstruction: return "Instruction";
        case CacheData: return "Data";
        case CacheTrace: return "Trace";
        default: return "Unknown";
    }
}

} // namespace

Result<hardware::CpuTopologyInfo> CpuTopologyReader::readSystem() {
    DWORD bufferSize = 0;
    (void)GetLogicalProcessorInformationEx(RelationAll, nullptr, &bufferSize);
    const DWORD sizeErr = GetLastError();
    if (bufferSize == 0 || sizeErr != ERROR_INSUFFICIENT_BUFFER) {
        return Result<hardware::CpuTopologyInfo>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to query CPU topology buffer size.",
            static_cast<uint32_t>(sizeErr),
            "GetLogicalProcessorInformationEx(RelationAll) size query failed"});
    }

    std::vector<uint8_t> buffer(bufferSize);
    if (!GetLogicalProcessorInformationEx(
            RelationAll,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()),
            &bufferSize)) {
        const DWORD err = GetLastError();
        return Result<hardware::CpuTopologyInfo>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to read CPU topology.",
            static_cast<uint32_t>(err),
            "GetLogicalProcessorInformationEx(RelationAll) failed"});
    }

    hardware::CpuTopologyInfo info;
    constexpr wchar_t kCpuKey[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    info.brandName = readRegString(HKEY_LOCAL_MACHINE, kCpuKey, L"ProcessorNameString");
    info.identifier = readRegString(HKEY_LOCAL_MACHINE, kCpuKey, L"Identifier");
    info.nominalMhz = readRegDword(HKEY_LOCAL_MACHINE, kCpuKey, L"~MHz");

    std::vector<uint8_t> coreEfficiencyClasses;
    struct CacheKey {
        uint8_t level;
        int type;
        uint64_t sizeBytes;
        bool operator<(const CacheKey& o) const noexcept {
            if (level != o.level) return level < o.level;
            if (type != o.type) return type < o.type;
            return sizeBytes < o.sizeBytes;
        }
    };
    std::map<CacheKey, uint32_t> cacheCounts;

    size_t offset = 0;
    while (offset + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) <= bufferSize) {
        const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
            buffer.data() + offset);
        if (entry->Size == 0 || offset + entry->Size > bufferSize) {
            break;
        }

        switch (entry->Relationship) {
            case RelationProcessorPackage:
                ++info.packageCount;
                break;
            case RelationProcessorCore: {
                ++info.physicalCoreCount;
                coreEfficiencyClasses.push_back(entry->Processor.EfficiencyClass);
                for (WORD g = 0; g < entry->Processor.GroupCount; ++g) {
                    const uint64_t mask = static_cast<uint64_t>(entry->Processor.GroupMask[g].Mask);
                    info.logicalProcessorCount += static_cast<uint32_t>(std::popcount(mask));
                }
                break;
            }
            case RelationNumaNode:
                ++info.numaNodeCount;
                break;
            case RelationCache: {
                const CacheKey key{
                    entry->Cache.Level,
                    static_cast<int>(entry->Cache.Type),
                    static_cast<uint64_t>(entry->Cache.CacheSize)};
                ++cacheCounts[key];
                break;
            }
            default:
                break;
        }

        offset += entry->Size;
    }

    if (!coreEfficiencyClasses.empty()) {
        const auto [minIt, maxIt] = std::minmax_element(
            coreEfficiencyClasses.begin(), coreEfficiencyClasses.end());
        if (*minIt == *maxIt) {
            info.performanceCoreCount = info.physicalCoreCount;
            info.efficiencyCoreCount = 0;
        } else {
            for (uint8_t cls : coreEfficiencyClasses) {
                if (cls == *maxIt) {
                    ++info.performanceCoreCount;
                } else {
                    ++info.efficiencyCoreCount;
                }
            }
        }
    }

    info.caches.reserve(cacheCounts.size());
    for (const auto& [key, count] : cacheCounts) {
        hardware::CpuCacheInfo c;
        c.level = key.level;
        c.type = cacheTypeToString(static_cast<PROCESSOR_CACHE_TYPE>(key.type));
        c.sizeBytes = key.sizeBytes;
        c.instanceCount = count;
        info.caches.push_back(std::move(c));
    }

    return Result<hardware::CpuTopologyInfo>::ok(std::move(info));
}

} // namespace lcc::platform::win32
