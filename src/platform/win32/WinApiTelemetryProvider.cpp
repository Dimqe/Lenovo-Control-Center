#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "WinApiTelemetryProvider.hpp"

#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <powrprof.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lcc {

namespace {

constexpr double kBytesPerMiB = 1024.0 * 1024.0;

// Documented MSDN structure for CallNtPowerInformation(ProcessorInformation).
struct LccProcessorPowerInformation {
    ULONG number;
    ULONG maxMhz;
    ULONG currentMhz;
    ULONG mhzLimit;
    ULONG maxIdleState;
    ULONG currentIdleState;
};

int64_t currentMonotonicNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t currentUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string wideToUtf8(const wchar_t* wideStr) {
    if (!wideStr || *wideStr == L'\0') {
        return {};
    }
    const int required = WideCharToMultiByte(CP_UTF8, 0, wideStr, -1, nullptr, 0, nullptr, nullptr);
    if (required <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(required - 1), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8,
        0,
        wideStr,
        -1,
        out.data(),
        required,
        nullptr,
        nullptr);
    if (written <= 0) {
        return {};
    }
    return out;
}

uint64_t packLuid(const LUID& luid) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(luid.HighPart)) << 32) |
        static_cast<uint64_t>(static_cast<uint32_t>(luid.LowPart));
}

bool parseHexU32(std::wstring_view str, size_t& pos, uint32_t& outValue) noexcept {
    if (pos + 2 > str.size()) {
        return false;
    }
    if (str[pos] != L'0' || (str[pos + 1] != L'x' && str[pos + 1] != L'X')) {
        return false;
    }
    pos += 2;
    uint32_t val = 0;
    size_t digits = 0;
    while (pos < str.size() && digits < 8) {
        const wchar_t ch = str[pos];
        uint32_t nibble = 0;
        if (ch >= L'0' && ch <= L'9') {
            nibble = static_cast<uint32_t>(ch - L'0');
        } else if (ch >= L'a' && ch <= L'f') {
            nibble = static_cast<uint32_t>(10 + (ch - L'a'));
        } else if (ch >= L'A' && ch <= L'F') {
            nibble = static_cast<uint32_t>(10 + (ch - L'A'));
        } else {
            break;
        }
        val = (val << 4) | nibble;
        ++pos;
        ++digits;
    }
    if (digits == 0) {
        return false;
    }
    outValue = val;
    return true;
}

/// Extracts LUID and trailing engine suffix from PDH GPU instance names such as:
///   "pid_1234_luid_0x00000000_0x00012ABC_phys_0_eng_0_engtype_3D"
///   "luid_0x00000000_0x00012ABC_phys_0"
bool parsePdhGpuLuid(std::wstring_view instanceName, uint64_t& outLuid, std::wstring& outSuffix) {
    std::wstring lower;
    lower.reserve(instanceName.size());
    for (wchar_t ch : instanceName) {
        lower.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
    }

    const size_t markerPos = lower.find(L"luid_");
    if (markerPos == std::wstring::npos) {
        return false;
    }

    size_t pos = markerPos + 5; // right after "luid_"
    uint32_t highPart = 0;
    if (!parseHexU32(lower, pos, highPart)) {
        return false;
    }
    if (pos >= lower.size() || lower[pos] != L'_') {
        return false;
    }
    ++pos;

    uint32_t lowPart = 0;
    if (!parseHexU32(lower, pos, lowPart)) {
        return false;
    }

    outLuid = (static_cast<uint64_t>(highPart) << 32) | static_cast<uint64_t>(lowPart);
    if (pos < lower.size() && lower[pos] == L'_') {
        ++pos;
    }
    outSuffix = lower.substr(pos);
    return true;
}

bool readScalarDoubleCounter(PDH_HCOUNTER counter, double& outValue) noexcept {
    if (!counter) {
        return false;
    }
    PDH_FMT_COUNTERVALUE fmt{};
    const PDH_STATUS status = PdhGetFormattedCounterValue(
        counter,
        PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
        nullptr,
        &fmt);
    if (status != ERROR_SUCCESS) {
        return false;
    }
    if (fmt.CStatus != static_cast<DWORD>(PDH_CSTATUS_VALID_DATA) &&
        fmt.CStatus != static_cast<DWORD>(PDH_CSTATUS_NEW_DATA)) {
        return false;
    }
    if (!std::isfinite(fmt.doubleValue)) {
        return false;
    }
    outValue = fmt.doubleValue;
    return true;
}

bool readArrayDoubleCounter(
    PDH_HCOUNTER counter,
    std::vector<std::pair<std::wstring, double>>& outItems) {
    outItems.clear();
    if (!counter) {
        return false;
    }

    DWORD bufferSize = 0;
    DWORD itemCount = 0;
    PDH_STATUS status = PdhGetFormattedCounterArrayW(
        counter,
        PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
        &bufferSize,
        &itemCount,
        nullptr);

    if (status != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufferSize == 0) {
        return false;
    }

    std::vector<std::byte> buffer;
    for (int attempt = 0; attempt < 3; ++attempt) {
        buffer.resize(bufferSize);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        status = PdhGetFormattedCounterArrayW(
            counter,
            PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
            &bufferSize,
            &itemCount,
            items);
        if (status == ERROR_SUCCESS) {
            outItems.reserve(itemCount);
            for (DWORD i = 0; i < itemCount; ++i) {
                const auto& item = items[i];
                if (item.FmtValue.CStatus != static_cast<DWORD>(PDH_CSTATUS_VALID_DATA) &&
                    item.FmtValue.CStatus != static_cast<DWORD>(PDH_CSTATUS_NEW_DATA)) {
                    continue;
                }
                if (!std::isfinite(item.FmtValue.doubleValue)) {
                    continue;
                }
                std::wstring name = item.szName ? std::wstring(item.szName) : std::wstring{};
                outItems.emplace_back(std::move(name), item.FmtValue.doubleValue);
            }
            return true;
        }
        if (status != static_cast<PDH_STATUS>(PDH_MORE_DATA)) {
            return false;
        }
    }

    return false;
}

SensorSample makeSample(
    std::string sensorId,
    double value,
    int64_t monoNs,
    int64_t utcMs) {
    SensorSample s;
    s.sensorId = std::move(sensorId);
    s.value = value;
    s.monotonicTimestampNs = monoNs;
    s.utcTimestampMs = utcMs;
    s.status = SensorAvailability::Available;
    s.errorCode = ErrorCode::None;
    return s;
}

SensorDescriptor makeDesc(
    std::string id,
    std::string name,
    SensorCategory category,
    std::string unit) {
    SensorDescriptor d;
    d.id = std::move(id);
    d.name = std::move(name);
    d.category = category;
    d.unit = std::move(unit);
    d.sourceTier = PrivilegeTier::StandardUser;
    d.supportsHistory = true;
    return d;
}

} // namespace

struct WinApiTelemetryProvider::Impl {
    struct AdapterRecord {
        DxgiAdapterInfo info;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    };

    mutable std::mutex mutex;

    // PDH query & counters (locale-independent via PdhAddEnglishCounterW)
    PDH_HQUERY pdhQuery{nullptr};
    PDH_HCOUNTER cpuUtilCounter{nullptr};
    PDH_HCOUNTER diskReadCounter{nullptr};
    PDH_HCOUNTER diskWriteCounter{nullptr};
    PDH_HCOUNTER diskActiveCounter{nullptr};
    PDH_HCOUNTER netRecvCounter{nullptr};
    PDH_HCOUNTER netSentCounter{nullptr};
    PDH_HCOUNTER gpuEngineCounter{nullptr};
    PDH_HCOUNTER gpuMemDedicatedCounter{nullptr};
    PDH_HCOUNTER gpuMemSharedCounter{nullptr};
    bool pdhPrimed{false};

    // DXGI 1.4 factory & adapters
    Microsoft::WRL::ComPtr<IDXGIFactory4> dxgiFactory;
    std::vector<AdapterRecord> adapters;
    std::unordered_map<uint64_t, uint32_t> luidToAdapterIndex;

    Impl() {
        initPdhLocked();
        initDxgiLocked();
    }

    ~Impl() {
        if (pdhQuery) {
            PdhCloseQuery(pdhQuery);
            pdhQuery = nullptr;
        }
    }

    void initPdhLocked() {
        if (PdhOpenQueryW(nullptr, 0, &pdhQuery) != ERROR_SUCCESS) {
            pdhQuery = nullptr;
            return;
        }

        // Locale-independent English counters via PdhAddEnglishCounterW.
        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\Processor Information(_Total)\\% Processor Utility",
                0,
                &cpuUtilCounter) != ERROR_SUCCESS) {
            cpuUtilCounter = nullptr;
            if (PdhAddEnglishCounterW(
                    pdhQuery,
                    L"\\Processor(_Total)\\% Processor Time",
                    0,
                    &cpuUtilCounter) != ERROR_SUCCESS) {
                cpuUtilCounter = nullptr;
            }
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec",
                0,
                &diskReadCounter) != ERROR_SUCCESS) {
            diskReadCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec",
                0,
                &diskWriteCounter) != ERROR_SUCCESS) {
            diskWriteCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\PhysicalDisk(_Total)\\% Disk Time",
                0,
                &diskActiveCounter) != ERROR_SUCCESS) {
            diskActiveCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\Network Interface(*)\\Bytes Received/sec",
                0,
                &netRecvCounter) != ERROR_SUCCESS) {
            netRecvCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\Network Interface(*)\\Bytes Sent/sec",
                0,
                &netSentCounter) != ERROR_SUCCESS) {
            netSentCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\GPU Engine(*)\\Utilization Percentage",
                0,
                &gpuEngineCounter) != ERROR_SUCCESS) {
            gpuEngineCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\GPU Adapter Memory(*)\\Dedicated Usage",
                0,
                &gpuMemDedicatedCounter) != ERROR_SUCCESS) {
            gpuMemDedicatedCounter = nullptr;
        }

        if (PdhAddEnglishCounterW(
                pdhQuery,
                L"\\GPU Adapter Memory(*)\\Shared Usage",
                0,
                &gpuMemSharedCounter) != ERROR_SUCCESS) {
            gpuMemSharedCounter = nullptr;
        }

        // Prime PDH baseline so rate counters have a prior raw sample on first sample() call.
        if (PdhCollectQueryData(pdhQuery) == ERROR_SUCCESS) {
            pdhPrimed = true;
        }
    }

    void initDxgiLocked() {
        adapters.clear();
        luidToAdapterIndex.clear();
        dxgiFactory.Reset();

        const HRESULT hrFactory = CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory));
        if (FAILED(hrFactory) || !dxgiFactory) {
            dxgiFactory.Reset();
            return;
        }

        std::vector<AdapterRecord> hardwareAdapters;
        std::vector<AdapterRecord> softwareAdapters;

        for (UINT idx = 0;; ++idx) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter1;
            const HRESULT hrEnum = dxgiFactory->EnumAdapters1(idx, &adapter1);
            if (hrEnum == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(hrEnum) || !adapter1) {
                break;
            }

            DXGI_ADAPTER_DESC1 desc1{};
            if (FAILED(adapter1->GetDesc1(&desc1))) {
                continue;
            }

            Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
            (void)adapter1.As(&adapter3);

            AdapterRecord rec;
            rec.info.name = wideToUtf8(desc1.Description);
            rec.info.vendorId = desc1.VendorId;
            rec.info.deviceId = desc1.DeviceId;
            rec.info.luid = packLuid(desc1.AdapterLuid);
            rec.info.dedicatedVideoMemoryBytes = static_cast<uint64_t>(desc1.DedicatedVideoMemory);
            rec.info.sharedSystemMemoryBytes = static_cast<uint64_t>(desc1.SharedSystemMemory);
            rec.info.isSoftware = (desc1.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            rec.adapter3 = std::move(adapter3);

            if (rec.info.isSoftware) {
                softwareAdapters.push_back(std::move(rec));
            } else {
                hardwareAdapters.push_back(std::move(rec));
            }
        }

        auto& chosen = hardwareAdapters.empty() ? softwareAdapters : hardwareAdapters;
        adapters.reserve(chosen.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(chosen.size()); ++i) {
            chosen[i].info.index = i;
            luidToAdapterIndex[chosen[i].info.luid] = i;
            adapters.push_back(std::move(chosen[i]));
        }
    }

    void ensureDxgiCurrentLocked() {
        if (!dxgiFactory || !dxgiFactory->IsCurrent()) {
            initDxgiLocked();
        }
    }
};

WinApiTelemetryProvider::WinApiTelemetryProvider()
    : impl_(std::make_unique<Impl>()) {}

WinApiTelemetryProvider::~WinApiTelemetryProvider() = default;

std::string WinApiTelemetryProvider::id() const {
    return "winapi.telemetry";
}

PrivilegeTier WinApiTelemetryProvider::tier() const {
    return PrivilegeTier::StandardUser;
}

bool WinApiTelemetryProvider::isAvailable() const {
    return impl_ != nullptr;
}

std::vector<DxgiAdapterInfo> WinApiTelemetryProvider::dxgiAdapters() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<DxgiAdapterInfo> result;
    result.reserve(impl_->adapters.size());
    for (const auto& rec : impl_->adapters) {
        result.push_back(rec.info);
    }
    return result;
}

Result<std::vector<SensorDescriptor>> WinApiTelemetryProvider::enumerateSensors() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->ensureDxgiCurrentLocked();

    std::vector<SensorDescriptor> descriptors;
    descriptors.reserve(32);

    // CPU
    if (impl_->cpuUtilCounter) {
        descriptors.push_back(makeDesc("cpu.pdh.utilization", "CPU Utilization", SensorCategory::Cpu, "%"));
    }
    descriptors.push_back(makeDesc("cpu.ntpower.current_mhz", "CPU Frequency (Avg)", SensorCategory::Cpu, "MHz"));
    descriptors.push_back(makeDesc("cpu.ntpower.max_mhz", "CPU Max Frequency", SensorCategory::Cpu, "MHz"));

    // Memory (GlobalMemoryStatusEx)
    descriptors.push_back(makeDesc("memory.winapi.load_pct", "Memory Load", SensorCategory::Memory, "%"));
    descriptors.push_back(makeDesc("memory.winapi.used_mb", "Memory Used", SensorCategory::Memory, "MB"));
    descriptors.push_back(makeDesc("memory.winapi.available_mb", "Memory Available", SensorCategory::Memory, "MB"));
    descriptors.push_back(makeDesc("memory.winapi.total_mb", "Memory Total", SensorCategory::Memory, "MB"));

    // Storage (PDH PhysicalDisk)
    if (impl_->diskReadCounter) {
        descriptors.push_back(makeDesc("storage.pdh.read_mbs", "Disk Read Throughput", SensorCategory::Storage, "MB/s"));
    }
    if (impl_->diskWriteCounter) {
        descriptors.push_back(makeDesc("storage.pdh.write_mbs", "Disk Write Throughput", SensorCategory::Storage, "MB/s"));
    }
    if (impl_->diskActiveCounter) {
        descriptors.push_back(makeDesc("storage.pdh.active_pct", "Disk Active Time", SensorCategory::Storage, "%"));
    }

    // Network (PDH Network Interface)
    if (impl_->netRecvCounter) {
        descriptors.push_back(makeDesc("system.pdh.net_recv_mbs", "Network Receive", SensorCategory::System, "MB/s"));
    }
    if (impl_->netSentCounter) {
        descriptors.push_back(makeDesc("system.pdh.net_sent_mbs", "Network Send", SensorCategory::System, "MB/s"));
    }

    // GPU (PDH aggregate + per-adapter DXGI 1.4 & PDH)
    if (impl_->gpuEngineCounter) {
        descriptors.push_back(makeDesc("gpu.pdh.utilization", "GPU Utilization", SensorCategory::Gpu, "%"));
    }
    if (impl_->gpuMemDedicatedCounter) {
        descriptors.push_back(makeDesc("gpu.pdh.vram_dedicated_mb", "GPU Dedicated VRAM Used", SensorCategory::Gpu, "MB"));
    }
    if (impl_->gpuMemSharedCounter) {
        descriptors.push_back(makeDesc("gpu.pdh.vram_shared_mb", "GPU Shared Memory Used", SensorCategory::Gpu, "MB"));
    }

    for (const auto& rec : impl_->adapters) {
        const std::string idxStr = std::to_string(rec.info.index);
        const std::string prefix = "gpu.dxgi." + idxStr + ".";
        const std::string labelPrefix = rec.info.name.empty()
            ? ("GPU " + idxStr)
            : rec.info.name;

        descriptors.push_back(makeDesc(prefix + "vram_total_mb", labelPrefix + " Dedicated VRAM Total", SensorCategory::Gpu, "MB"));
        if (rec.adapter3) {
            descriptors.push_back(makeDesc(prefix + "process_budget_mb", labelPrefix + " Process VRAM Budget", SensorCategory::Gpu, "MB"));
            descriptors.push_back(makeDesc(prefix + "process_usage_mb", labelPrefix + " Process VRAM Usage", SensorCategory::Gpu, "MB"));
            descriptors.push_back(makeDesc(prefix + "nonlocal_budget_mb", labelPrefix + " Process Shared Budget", SensorCategory::Gpu, "MB"));
            descriptors.push_back(makeDesc(prefix + "nonlocal_usage_mb", labelPrefix + " Process Shared Usage", SensorCategory::Gpu, "MB"));
        }

        if (impl_->gpuEngineCounter) {
            descriptors.push_back(makeDesc("gpu.pdh." + idxStr + ".utilization", labelPrefix + " Utilization", SensorCategory::Gpu, "%"));
        }
        if (impl_->gpuMemDedicatedCounter) {
            descriptors.push_back(makeDesc("gpu.pdh." + idxStr + ".vram_dedicated_mb", labelPrefix + " Dedicated VRAM Used", SensorCategory::Gpu, "MB"));
        }
        if (impl_->gpuMemSharedCounter) {
            descriptors.push_back(makeDesc("gpu.pdh." + idxStr + ".vram_shared_mb", labelPrefix + " Shared Memory Used", SensorCategory::Gpu, "MB"));
        }
    }

    // Power (GetSystemPowerStatus)
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) != 0) {
        if (sps.ACLineStatus != 255) {
            descriptors.push_back(makeDesc("power.winapi.ac_online", "AC Power Online", SensorCategory::Power, "bool"));
        }
        if ((sps.BatteryFlag & 128) == 0 && sps.BatteryLifePercent <= 100) {
            descriptors.push_back(makeDesc("power.winapi.battery_pct", "Battery Charge", SensorCategory::Power, "%"));
            if (sps.BatteryLifeTime != 0xFFFFFFFFU) {
                descriptors.push_back(makeDesc("power.winapi.battery_life_min", "Battery Remaining", SensorCategory::Power, "min"));
            }
        }
    }

    return Result<std::vector<SensorDescriptor>>::ok(std::move(descriptors));
}

Result<std::vector<SensorSample>> WinApiTelemetryProvider::sample(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(
            Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);

    const int64_t monoNs = currentMonotonicNs();
    const int64_t utcMs = currentUtcMs();
    std::vector<SensorSample> samples;
    samples.reserve(32);

    // 1. PDH collection (CPU, Disk, Network, GPU Engine, GPU Adapter Memory)
    if (impl_->pdhQuery && !stopToken.stop_requested()) {
        const PDH_STATUS collectStatus = PdhCollectQueryData(impl_->pdhQuery);
        if (collectStatus == ERROR_SUCCESS) {
            if (!impl_->pdhPrimed) {
                impl_->pdhPrimed = true;
            } else {
                double val = 0.0;
                if (readScalarDoubleCounter(impl_->cpuUtilCounter, val)) {
                    samples.push_back(makeSample("cpu.pdh.utilization", std::clamp(val, 0.0, 100.0), monoNs, utcMs));
                }
                if (readScalarDoubleCounter(impl_->diskReadCounter, val)) {
                    samples.push_back(makeSample("storage.pdh.read_mbs", std::max(0.0, val) / kBytesPerMiB, monoNs, utcMs));
                }
                if (readScalarDoubleCounter(impl_->diskWriteCounter, val)) {
                    samples.push_back(makeSample("storage.pdh.write_mbs", std::max(0.0, val) / kBytesPerMiB, monoNs, utcMs));
                }
                if (readScalarDoubleCounter(impl_->diskActiveCounter, val)) {
                    samples.push_back(makeSample("storage.pdh.active_pct", std::clamp(val, 0.0, 100.0), monoNs, utcMs));
                }

                std::vector<std::pair<std::wstring, double>> arrayItems;

                if (readArrayDoubleCounter(impl_->netRecvCounter, arrayItems)) {
                    double totalBytesPerSec = 0.0;
                    for (const auto& [name, v] : arrayItems) {
                        (void)name;
                        totalBytesPerSec += std::max(0.0, v);
                    }
                    samples.push_back(makeSample("system.pdh.net_recv_mbs", totalBytesPerSec / kBytesPerMiB, monoNs, utcMs));
                }

                if (readArrayDoubleCounter(impl_->netSentCounter, arrayItems)) {
                    double totalBytesPerSec = 0.0;
                    for (const auto& [name, v] : arrayItems) {
                        (void)name;
                        totalBytesPerSec += std::max(0.0, v);
                    }
                    samples.push_back(makeSample("system.pdh.net_sent_mbs", totalBytesPerSec / kBytesPerMiB, monoNs, utcMs));
                }

                // GPU Engine(*)\Utilization Percentage
                if (readArrayDoubleCounter(impl_->gpuEngineCounter, arrayItems) && !arrayItems.empty()) {
                    // Sum across PIDs per (adapter LUID, engine bucket), then take max across engines per adapter.
                    std::unordered_map<uint64_t, std::unordered_map<std::wstring, double>> perAdapterEngineSums;
                    for (const auto& [instName, v] : arrayItems) {
                        uint64_t luid = 0;
                        std::wstring suffix;
                        if (!parsePdhGpuLuid(instName, luid, suffix)) {
                            continue;
                        }
                        perAdapterEngineSums[luid][suffix] += std::max(0.0, v);
                    }

                    double overallMaxUtil = 0.0;
                    bool anyGpuUtil = false;
                    for (const auto& [luid, engines] : perAdapterEngineSums) {
                        double adapterMax = 0.0;
                        for (const auto& [engineKey, sumUtil] : engines) {
                            (void)engineKey;
                            adapterMax = std::max(adapterMax, std::clamp(sumUtil, 0.0, 100.0));
                        }
                        overallMaxUtil = std::max(overallMaxUtil, adapterMax);
                        anyGpuUtil = true;

                        const auto mapIt = impl_->luidToAdapterIndex.find(luid);
                        if (mapIt != impl_->luidToAdapterIndex.end()) {
                            samples.push_back(makeSample(
                                "gpu.pdh." + std::to_string(mapIt->second) + ".utilization",
                                adapterMax,
                                monoNs,
                                utcMs));
                        }
                    }

                    if (anyGpuUtil) {
                        samples.push_back(makeSample("gpu.pdh.utilization", overallMaxUtil, monoNs, utcMs));
                    }
                }

                // GPU Adapter Memory(*)\Dedicated Usage
                if (readArrayDoubleCounter(impl_->gpuMemDedicatedCounter, arrayItems) && !arrayItems.empty()) {
                    double totalDedicatedBytes = 0.0;
                    std::unordered_map<uint64_t, double> perLuidBytes;
                    for (const auto& [instName, v] : arrayItems) {
                        const double bytes = std::max(0.0, v);
                        totalDedicatedBytes += bytes;
                        uint64_t luid = 0;
                        std::wstring suffix;
                        if (parsePdhGpuLuid(instName, luid, suffix)) {
                            perLuidBytes[luid] += bytes;
                        }
                    }

                    samples.push_back(makeSample(
                        "gpu.pdh.vram_dedicated_mb",
                        totalDedicatedBytes / kBytesPerMiB,
                        monoNs,
                        utcMs));
                    for (const auto& [luid, bytes] : perLuidBytes) {
                        const auto mapIt = impl_->luidToAdapterIndex.find(luid);
                        if (mapIt != impl_->luidToAdapterIndex.end()) {
                            samples.push_back(makeSample(
                                "gpu.pdh." + std::to_string(mapIt->second) + ".vram_dedicated_mb",
                                bytes / kBytesPerMiB,
                                monoNs,
                                utcMs));
                        }
                    }
                }

                // GPU Adapter Memory(*)\Shared Usage
                if (readArrayDoubleCounter(impl_->gpuMemSharedCounter, arrayItems) && !arrayItems.empty()) {
                    double totalSharedBytes = 0.0;
                    std::unordered_map<uint64_t, double> perLuidBytes;
                    for (const auto& [instName, v] : arrayItems) {
                        const double bytes = std::max(0.0, v);
                        totalSharedBytes += bytes;
                        uint64_t luid = 0;
                        std::wstring suffix;
                        if (parsePdhGpuLuid(instName, luid, suffix)) {
                            perLuidBytes[luid] += bytes;
                        }
                    }

                    samples.push_back(makeSample(
                        "gpu.pdh.vram_shared_mb",
                        totalSharedBytes / kBytesPerMiB,
                        monoNs,
                        utcMs));
                    for (const auto& [luid, bytes] : perLuidBytes) {
                        const auto mapIt = impl_->luidToAdapterIndex.find(luid);
                        if (mapIt != impl_->luidToAdapterIndex.end()) {
                            samples.push_back(makeSample(
                                "gpu.pdh." + std::to_string(mapIt->second) + ".vram_shared_mb",
                                bytes / kBytesPerMiB,
                                monoNs,
                                utcMs));
                        }
                    }
                }
            }
        }
    }

    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(
            Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
    }

    // 2. GlobalMemoryStatusEx
    MEMORYSTATUSEX memStatus{};
    memStatus.dwLength = sizeof(memStatus);
    if (GlobalMemoryStatusEx(&memStatus) != 0) {
        const double totalMb = static_cast<double>(memStatus.ullTotalPhys) / kBytesPerMiB;
        const double availMb = static_cast<double>(memStatus.ullAvailPhys) / kBytesPerMiB;
        const double usedMb = std::max(0.0, totalMb - availMb);
        samples.push_back(makeSample("memory.winapi.load_pct", static_cast<double>(memStatus.dwMemoryLoad), monoNs, utcMs));
        samples.push_back(makeSample("memory.winapi.used_mb", usedMb, monoNs, utcMs));
        samples.push_back(makeSample("memory.winapi.available_mb", availMb, monoNs, utcMs));
        samples.push_back(makeSample("memory.winapi.total_mb", totalMb, monoNs, utcMs));
    }

    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(
            Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
    }

    // 3. DXGI 1.4 (IDXGIFactory4 / IDXGIAdapter3) process budget & adapter VRAM total
    impl_->ensureDxgiCurrentLocked();
    for (const auto& rec : impl_->adapters) {
        if (stopToken.stop_requested()) {
            return Result<std::vector<SensorSample>>::err(
                Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
        }

        const std::string prefix = "gpu.dxgi." + std::to_string(rec.info.index) + ".";
        samples.push_back(makeSample(
            prefix + "vram_total_mb",
            static_cast<double>(rec.info.dedicatedVideoMemoryBytes) / kBytesPerMiB,
            monoNs,
            utcMs));

        if (rec.adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO localInfo{};
            if (SUCCEEDED(rec.adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localInfo))) {
                samples.push_back(makeSample(
                    prefix + "process_budget_mb",
                    static_cast<double>(localInfo.Budget) / kBytesPerMiB,
                    monoNs,
                    utcMs));
                samples.push_back(makeSample(
                    prefix + "process_usage_mb",
                    static_cast<double>(localInfo.CurrentUsage) / kBytesPerMiB,
                    monoNs,
                    utcMs));
            }

            DXGI_QUERY_VIDEO_MEMORY_INFO nonLocalInfo{};
            if (SUCCEEDED(rec.adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocalInfo))) {
                samples.push_back(makeSample(
                    prefix + "nonlocal_budget_mb",
                    static_cast<double>(nonLocalInfo.Budget) / kBytesPerMiB,
                    monoNs,
                    utcMs));
                samples.push_back(makeSample(
                    prefix + "nonlocal_usage_mb",
                    static_cast<double>(nonLocalInfo.CurrentUsage) / kBytesPerMiB,
                    monoNs,
                    utcMs));
            }
        }
    }

    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(
            Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
    }

    // 4. GetSystemPowerStatus
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) != 0) {
        if (sps.ACLineStatus != 255) {
            samples.push_back(makeSample("power.winapi.ac_online", sps.ACLineStatus == 1 ? 1.0 : 0.0, monoNs, utcMs));
        }
        if ((sps.BatteryFlag & 128) == 0 && sps.BatteryLifePercent <= 100) {
            samples.push_back(makeSample("power.winapi.battery_pct", static_cast<double>(sps.BatteryLifePercent), monoNs, utcMs));
            if (sps.BatteryLifeTime != 0xFFFFFFFFU) {
                samples.push_back(makeSample(
                    "power.winapi.battery_life_min",
                    static_cast<double>(sps.BatteryLifeTime) / 60.0,
                    monoNs,
                    utcMs));
            }
        }
    }

    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(
            Error{ErrorCode::Cancelled, "WinApiTelemetryProvider::sample cancelled", 0, "stop_token"});
    }

    // 5. CallNtPowerInformation(ProcessorInformation)
    DWORD cpuCount = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (cpuCount == 0) {
        SYSTEM_INFO sysInfo{};
        GetSystemInfo(&sysInfo);
        cpuCount = sysInfo.dwNumberOfProcessors;
    }
    if (cpuCount > 0) {
        std::vector<LccProcessorPowerInformation> procInfo(cpuCount);
        const ULONG bufBytes = static_cast<ULONG>(procInfo.size() * sizeof(LccProcessorPowerInformation));
        const LONG ntStatus = CallNtPowerInformation(
            ProcessorInformation,
            nullptr,
            0,
            procInfo.data(),
            bufBytes);
        if (ntStatus == 0) {
            double sumCurrentMhz = 0.0;
            ULONG maxMhz = 0;
            for (const auto& info : procInfo) {
                sumCurrentMhz += static_cast<double>(info.currentMhz);
                maxMhz = std::max(maxMhz, info.maxMhz);
            }
            const double avgCurrentMhz = sumCurrentMhz / static_cast<double>(procInfo.size());
            samples.push_back(makeSample("cpu.ntpower.current_mhz", avgCurrentMhz, monoNs, utcMs));
            samples.push_back(makeSample("cpu.ntpower.max_mhz", static_cast<double>(maxMhz), monoNs, utcMs));
        }
    }

    return Result<std::vector<SensorSample>>::ok(std::move(samples));
}

} // namespace lcc
