#include "NvmlGpuProvider.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>

namespace lcc {

namespace {

constexpr double kUnavailableValue = std::numeric_limits<double>::quiet_NaN();
constexpr double kBytesPerMiB = 1024.0 * 1024.0;
constexpr double kMilliwattsPerWatt = 1000.0;

[[nodiscard]] int64_t nowMonotonicNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] int64_t nowUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] std::string sensorIdFor(uint32_t gpuIndex, const char* suffix) {
    return "gpu.nvml." + std::to_string(gpuIndex) + "." + suffix;
}

[[nodiscard]] std::string sensorNameFor(uint32_t gpuIndex, const char* label) {
    return "GPU " + std::to_string(gpuIndex) + " " + label;
}

[[nodiscard]] SensorSample makeAvailableSample(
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

[[nodiscard]] SensorSample makeUnavailableSample(
    std::string sensorId,
    int64_t monoNs,
    int64_t utcMs,
    ErrorCode code = ErrorCode::UnsupportedHardware) {
    SensorSample s;
    s.sensorId = std::move(sensorId);
    s.value = kUnavailableValue;
    s.monotonicTimestampNs = monoNs;
    s.utcTimestampMs = utcMs;
    s.status = SensorAvailability::Unavailable;
    s.errorCode = code;
    return s;
}

[[nodiscard]] SensorSample makeReadErrorSample(
    std::string sensorId,
    int64_t monoNs,
    int64_t utcMs,
    ErrorCode code = ErrorCode::SystemApiFailed) {
    SensorSample s;
    s.sensorId = std::move(sensorId);
    s.value = kUnavailableValue;
    s.monotonicTimestampNs = monoNs;
    s.utcTimestampMs = utcMs;
    s.status = SensorAvailability::ReadError;
    s.errorCode = code;
    return s;
}

[[nodiscard]] bool isOptionalUnsupported(nvml::nvmlReturn_t rc) noexcept {
    return rc == nvml::NVML_ERROR_NOT_SUPPORTED
        || rc == nvml::NVML_ERROR_NO_DATA
        || rc == nvml::NVML_ERROR_FUNCTION_NOT_FOUND
        || rc == nvml::NVML_ERROR_FREQ_NOT_SUPPORTED
        || rc == nvml::NVML_ERROR_DEPRECATED;
}

[[nodiscard]] bool isDeviceFatalError(nvml::nvmlReturn_t rc) noexcept {
    return rc == nvml::NVML_ERROR_GPU_IS_LOST
        || rc == nvml::NVML_ERROR_RESET_REQUIRED
        || rc == nvml::NVML_ERROR_DRIVER_NOT_LOADED
        || rc == nvml::NVML_ERROR_UNINITIALIZED
        || rc == nvml::NVML_ERROR_GPU_NOT_FOUND
        || rc == nvml::NVML_ERROR_LIB_RM_VERSION_MISMATCH;
}

[[nodiscard]] bool isMemoryV2CompatError(nvml::nvmlReturn_t rc) noexcept {
    return rc == nvml::NVML_ERROR_NOT_SUPPORTED
        || rc == nvml::NVML_ERROR_FUNCTION_NOT_FOUND
        || rc == nvml::NVML_ERROR_INVALID_ARGUMENT
        || rc == nvml::NVML_ERROR_ARGUMENT_VERSION_MISMATCH;
}

[[nodiscard]] bool extractFieldDouble(const nvml::nvmlFieldValue_t& fv, double& out) noexcept {
    switch (fv.valueType) {
        case nvml::NVML_VALUE_TYPE_DOUBLE:
            out = fv.value.dVal;
            return std::isfinite(out);
        case nvml::NVML_VALUE_TYPE_UNSIGNED_INT:
            out = static_cast<double>(fv.value.uiVal);
            return true;
        case nvml::NVML_VALUE_TYPE_UNSIGNED_LONG:
            out = static_cast<double>(fv.value.ulVal);
            return true;
        case nvml::NVML_VALUE_TYPE_UNSIGNED_LONG_LONG:
            out = static_cast<double>(fv.value.ullVal);
            return true;
        case nvml::NVML_VALUE_TYPE_SIGNED_LONG_LONG:
            out = static_cast<double>(fv.value.sllVal);
            return true;
        case nvml::NVML_VALUE_TYPE_SIGNED_INT:
            out = static_cast<double>(fv.value.siVal);
            return true;
        default:
            return false;
    }
}

template <typename Fn>
Fn resolveSymbol(HMODULE mod, const char* name) noexcept {
    return reinterpret_cast<Fn>(GetProcAddress(mod, name));
}

[[nodiscard]] nvml::NvmlLibraryLoader createSystem32Loader() {
    auto moduleHolder = std::make_shared<HMODULE>(nullptr);
    nvml::NvmlLibraryLoader loader;
    loader.load = [moduleHolder]() -> Result<nvml::NvmlApiTable> {
        if (*moduleHolder != nullptr) {
            FreeLibrary(*moduleHolder);
            *moduleHolder = nullptr;
        }
        HMODULE mod = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (mod == nullptr) {
            const DWORD err = GetLastError();
            return Result<nvml::NvmlApiTable>::err(Error{
                ErrorCode::UnsupportedHardware,
                "NVIDIA NVML library is not available on this system.",
                static_cast<uint32_t>(err),
                "LoadLibraryExW(nvml.dll, LOAD_LIBRARY_SEARCH_SYSTEM32) failed"});
        }

        nvml::NvmlApiTable table;
        // Required exports
        table.initV2 = resolveSymbol<nvml::FnNvmlInitV2>(mod, "nvmlInit_v2");
        table.shutdown = resolveSymbol<nvml::FnNvmlShutdown>(mod, "nvmlShutdown");
        table.deviceGetCountV2 = resolveSymbol<nvml::FnNvmlDeviceGetCountV2>(mod, "nvmlDeviceGetCount_v2");
        table.deviceGetHandleByIndexV2 =
            resolveSymbol<nvml::FnNvmlDeviceGetHandleByIndexV2>(mod, "nvmlDeviceGetHandleByIndex_v2");

        if (!table.hasRequiredExports()) {
            FreeLibrary(mod);
            return Result<nvml::NvmlApiTable>::err(Error{
                ErrorCode::UnsupportedHardware,
                "NVIDIA NVML library is missing required core exports.",
                0,
                "Required NVML core exports not found"});
        }

        // Optional exports
        table.errorString = resolveSymbol<nvml::FnNvmlErrorString>(mod, "nvmlErrorString");
        table.systemGetDriverVersion =
            resolveSymbol<nvml::FnNvmlSystemGetDriverVersion>(mod, "nvmlSystemGetDriverVersion");
        table.deviceGetName = resolveSymbol<nvml::FnNvmlDeviceGetName>(mod, "nvmlDeviceGetName");
        table.deviceGetUtilizationRates =
            resolveSymbol<nvml::FnNvmlDeviceGetUtilizationRates>(mod, "nvmlDeviceGetUtilizationRates");
        table.deviceGetMemoryInfo =
            resolveSymbol<nvml::FnNvmlDeviceGetMemoryInfo>(mod, "nvmlDeviceGetMemoryInfo");
        table.deviceGetMemoryInfoV2 =
            resolveSymbol<nvml::FnNvmlDeviceGetMemoryInfoV2>(mod, "nvmlDeviceGetMemoryInfo_v2");
        table.deviceGetTemperature =
            resolveSymbol<nvml::FnNvmlDeviceGetTemperature>(mod, "nvmlDeviceGetTemperature");
        table.deviceGetClockInfo =
            resolveSymbol<nvml::FnNvmlDeviceGetClockInfo>(mod, "nvmlDeviceGetClockInfo");
        table.deviceGetMaxClockInfo =
            resolveSymbol<nvml::FnNvmlDeviceGetMaxClockInfo>(mod, "nvmlDeviceGetMaxClockInfo");
        table.deviceGetPowerUsage =
            resolveSymbol<nvml::FnNvmlDeviceGetPowerUsage>(mod, "nvmlDeviceGetPowerUsage");
        table.deviceGetEnforcedPowerLimit =
            resolveSymbol<nvml::FnNvmlDeviceGetEnforcedPowerLimit>(mod, "nvmlDeviceGetEnforcedPowerLimit");
        table.deviceGetFanSpeed =
            resolveSymbol<nvml::FnNvmlDeviceGetFanSpeed>(mod, "nvmlDeviceGetFanSpeed");
        table.deviceGetCurrPcieLinkGeneration =
            resolveSymbol<nvml::FnNvmlDeviceGetCurrPcieLinkGeneration>(mod, "nvmlDeviceGetCurrPcieLinkGeneration");
        table.deviceGetCurrPcieLinkWidth =
            resolveSymbol<nvml::FnNvmlDeviceGetCurrPcieLinkWidth>(mod, "nvmlDeviceGetCurrPcieLinkWidth");
        table.deviceGetPcieThroughput =
            resolveSymbol<nvml::FnNvmlDeviceGetPcieThroughput>(mod, "nvmlDeviceGetPcieThroughput");
        table.deviceGetPerformanceState =
            resolveSymbol<nvml::FnNvmlDeviceGetPerformanceState>(mod, "nvmlDeviceGetPerformanceState");
        table.deviceGetFieldValues =
            resolveSymbol<nvml::FnNvmlDeviceGetFieldValues>(mod, "nvmlDeviceGetFieldValues");

        *moduleHolder = mod;
        return Result<nvml::NvmlApiTable>::ok(table);
    };
    loader.unload = [moduleHolder]() {
        if (*moduleHolder != nullptr) {
            FreeLibrary(*moduleHolder);
            *moduleHolder = nullptr;
        }
    };
    return loader;
}

void appendGpuDescriptors(uint32_t index, std::vector<SensorDescriptor>& out) {
    auto add = [&](const char* suffix, const char* label, SensorCategory cat, const char* unit, bool history = true) {
        SensorDescriptor d;
        d.id = sensorIdFor(index, suffix);
        d.name = sensorNameFor(index, label);
        d.category = cat;
        d.unit = unit;
        d.sourceTier = PrivilegeTier::StandardUser;
        d.supportsHistory = history;
        out.push_back(std::move(d));
    };

    add("utilization.gpu", "Utilization", SensorCategory::Gpu, "%");
    add("utilization.memory", "Memory Controller Utilization", SensorCategory::Gpu, "%");
    add("temp", "Temperature", SensorCategory::Gpu, "°C");
    add("temp.hotspot", "Hotspot Temperature", SensorCategory::Gpu, "°C");
    add("temp.memory", "Memory Temperature", SensorCategory::Gpu, "°C");
    add("vram.total", "VRAM Total", SensorCategory::Gpu, "MiB", false);
    add("vram.used", "VRAM Used", SensorCategory::Gpu, "MiB");
    add("vram.free", "VRAM Free", SensorCategory::Gpu, "MiB");
    add("vram.reserved", "VRAM Reserved", SensorCategory::Gpu, "MiB", false);
    add("clock.graphics", "Graphics Clock", SensorCategory::Gpu, "MHz");
    add("clock.sm", "SM Clock", SensorCategory::Gpu, "MHz");
    add("clock.memory", "Memory Clock", SensorCategory::Gpu, "MHz");
    add("clock.video", "Video Clock", SensorCategory::Gpu, "MHz");
    add("clock.graphics.max", "Max Graphics Clock", SensorCategory::Gpu, "MHz", false);
    add("clock.memory.max", "Max Memory Clock", SensorCategory::Gpu, "MHz", false);
    add("power.usage", "Power Usage", SensorCategory::Power, "W");
    add("power.limit", "Enforced Power Limit", SensorCategory::Power, "W", false);
    add("power.average", "Power Average", SensorCategory::Power, "W");
    add("power.instant", "Power Instant", SensorCategory::Power, "W");
    add("fan.speed", "Fan Speed", SensorCategory::Fan, "%");
    add("pcie.gen", "PCIe Link Generation", SensorCategory::Gpu, "Gen", false);
    add("pcie.width", "PCIe Link Width", SensorCategory::Gpu, "x", false);
    add("pcie.tx", "PCIe TX Throughput", SensorCategory::Gpu, "KB/s");
    add("pcie.rx", "PCIe RX Throughput", SensorCategory::Gpu, "KB/s");
    add("pstate", "Performance State", SensorCategory::Gpu, "P", false);
}

} // namespace

struct NvmlGpuProvider::Impl {
    struct DeviceSlot {
        uint32_t index{0};
        nvml::nvmlDevice_t handle{nullptr};
        NvmlGpuDeviceInfo info;
    };

    explicit Impl(nvml::NvmlLibraryLoader customLoader)
        : loader(std::move(customLoader)) {
        (void)initializeLocked();
    }

    ~Impl() {
        std::scoped_lock lock(mutex);
        shutdownLocked();
    }

    Result<void> initializeLocked() {
        if (initialized) {
            return Result<void>::ok();
        }

        shutdownLocked();

        if (!loader.load) {
            lastInitError = Error{
                ErrorCode::UnsupportedHardware,
                "NVML loader is not configured.",
                0,
                "NvmlLibraryLoader::load is null"};
            return Result<void>::err(lastInitError);
        }

        auto loadResult = loader.load();
        if (!loadResult.hasValue()) {
            lastInitError = loadResult.error();
            return Result<void>::err(lastInitError);
        }

        api = loadResult.value();
        libraryLoaded = true;

        if (!api.hasRequiredExports()) {
            shutdownLocked();
            lastInitError = Error{
                ErrorCode::UnsupportedHardware,
                "NVIDIA NVML library is missing required core exports.",
                0,
                "NvmlApiTable missing required core symbols"};
            return Result<void>::err(lastInitError);
        }

        const nvml::nvmlReturn_t initRc = api.initV2();
        if (initRc != nvml::NVML_SUCCESS) {
            shutdownLocked();
            lastInitError = Error{
                ErrorCode::SystemApiFailed,
                "Failed to initialize NVIDIA NVML.",
                static_cast<uint32_t>(initRc),
                "nvmlInit_v2 returned error"};
            return Result<void>::err(lastInitError);
        }

        nvmlInitialized = true;

        std::string driverVersion;
        if (api.systemGetDriverVersion != nullptr) {
            char verBuf[nvml::kDriverVersionBufferSize]{};
            if (api.systemGetDriverVersion(verBuf, nvml::kDriverVersionBufferSize) == nvml::NVML_SUCCESS) {
                verBuf[nvml::kDriverVersionBufferSize - 1] = '\0';
                driverVersion = verBuf;
            }
        }

        unsigned int deviceCount = 0;
        const nvml::nvmlReturn_t countRc = api.deviceGetCountV2(&deviceCount);
        if (countRc != nvml::NVML_SUCCESS) {
            shutdownLocked();
            lastInitError = Error{
                ErrorCode::SystemApiFailed,
                "Failed to query NVIDIA GPU count.",
                static_cast<uint32_t>(countRc),
                "nvmlDeviceGetCount_v2 returned error"};
            return Result<void>::err(lastInitError);
        }

        devices.clear();
        devices.reserve(deviceCount);
        for (unsigned int i = 0; i < deviceCount; ++i) {
            nvml::nvmlDevice_t handle = nullptr;
            if (api.deviceGetHandleByIndexV2(i, &handle) != nvml::NVML_SUCCESS || handle == nullptr) {
                continue;
            }

            DeviceSlot slot;
            slot.index = i;
            slot.handle = handle;
            slot.info.index = i;
            slot.info.driverVersion = driverVersion;
            if (api.deviceGetName != nullptr) {
                char nameBuf[nvml::kDeviceNameBufferSize]{};
                if (api.deviceGetName(handle, nameBuf, nvml::kDeviceNameBufferSize) == nvml::NVML_SUCCESS) {
                    nameBuf[nvml::kDeviceNameBufferSize - 1] = '\0';
                    slot.info.name = nameBuf;
                }
            }
            if (slot.info.name.empty()) {
                slot.info.name = "NVIDIA GPU " + std::to_string(i);
            }
            devices.push_back(std::move(slot));
        }

        if (devices.empty()) {
            shutdownLocked();
            lastInitError = Error{
                ErrorCode::UnsupportedHardware,
                "No compatible NVIDIA GPU devices detected.",
                0,
                "nvmlDeviceGetCount_v2 returned 0 usable devices"};
            return Result<void>::err(lastInitError);
        }

        initialized = true;
        needsReinit = false;
        lastInitError = Error{ErrorCode::None, {}, 0, {}};
        return Result<void>::ok();
    }

    void shutdownLocked() noexcept {
        devices.clear();
        if (nvmlInitialized && api.shutdown != nullptr) {
            (void)api.shutdown();
        }
        nvmlInitialized = false;
        initialized = false;
        api = nvml::NvmlApiTable{};
        if (libraryLoaded) {
            if (loader.unload) {
                loader.unload();
            }
            libraryLoaded = false;
        }
    }

    void sampleDeviceLocked(
        const DeviceSlot& slot,
        int64_t monoNs,
        int64_t utcMs,
        std::vector<SensorSample>& out) {
        const uint32_t idx = slot.index;
        nvml::nvmlDevice_t dev = slot.handle;
        bool fatalSeen = false;

        auto pushByRc = [&](const char* suffix, nvml::nvmlReturn_t rc, double value, bool invalidArgAsUnavailable = false) {
            std::string sid = sensorIdFor(idx, suffix);
            if (rc == nvml::NVML_SUCCESS && std::isfinite(value)) {
                out.push_back(makeAvailableSample(std::move(sid), value, monoNs, utcMs));
            } else if (isOptionalUnsupported(rc) || (invalidArgAsUnavailable && rc == nvml::NVML_ERROR_INVALID_ARGUMENT)) {
                out.push_back(makeUnavailableSample(std::move(sid), monoNs, utcMs));
            } else {
                if (isDeviceFatalError(rc)) {
                    fatalSeen = true;
                }
                out.push_back(makeReadErrorSample(std::move(sid), monoNs, utcMs));
            }
        };

        // 1. Utilization (GPU & Memory controller)
        if (api.deviceGetUtilizationRates != nullptr) {
            nvml::nvmlUtilization_t util{};
            const auto rc = api.deviceGetUtilizationRates(dev, &util);
            pushByRc("utilization.gpu", rc, static_cast<double>(util.gpu));
            pushByRc("utilization.memory", rc, static_cast<double>(util.memory));
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "utilization.gpu"), monoNs, utcMs));
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "utilization.memory"), monoNs, utcMs));
        }

        // 2. GPU Core Temperature
        if (api.deviceGetTemperature != nullptr) {
            unsigned int tempC = 0;
            const auto rc = api.deviceGetTemperature(dev, nvml::NVML_TEMPERATURE_GPU, &tempC);
            pushByRc("temp", rc, static_cast<double>(tempC));
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "temp"), monoNs, utcMs));
        }

        // 3. Hotspot temperature: explicitly Unavailable (not a public NVML Field ID per RS-04)
        out.push_back(makeUnavailableSample(sensorIdFor(idx, "temp.hotspot"), monoNs, utcMs));

        // 4. Field Values batch (Memory Temp 82, Power Average 185, Power Instant 186)
        if (api.deviceGetFieldValues != nullptr) {
            nvml::nvmlFieldValue_t fields[3]{};
            fields[0].fieldId = nvml::kFieldDevMemoryTemp;
            fields[1].fieldId = nvml::kFieldDevPowerAverage;
            fields[2].fieldId = nvml::kFieldDevPowerInstant;

            const auto batchRc = api.deviceGetFieldValues(dev, 3, fields);
            if (batchRc == nvml::NVML_SUCCESS) {
                double memTemp = 0.0;
                if (fields[0].nvmlReturn == nvml::NVML_SUCCESS && extractFieldDouble(fields[0], memTemp)) {
                    out.push_back(makeAvailableSample(sensorIdFor(idx, "temp.memory"), memTemp, monoNs, utcMs));
                } else {
                    pushByRc("temp.memory", fields[0].nvmlReturn, kUnavailableValue, true);
                }

                double avgPowerMw = 0.0;
                if (fields[1].nvmlReturn == nvml::NVML_SUCCESS && extractFieldDouble(fields[1], avgPowerMw)) {
                    out.push_back(makeAvailableSample(
                        sensorIdFor(idx, "power.average"), avgPowerMw / kMilliwattsPerWatt, monoNs, utcMs));
                } else {
                    pushByRc("power.average", fields[1].nvmlReturn, kUnavailableValue, true);
                }

                double instPowerMw = 0.0;
                if (fields[2].nvmlReturn == nvml::NVML_SUCCESS && extractFieldDouble(fields[2], instPowerMw)) {
                    out.push_back(makeAvailableSample(
                        sensorIdFor(idx, "power.instant"), instPowerMw / kMilliwattsPerWatt, monoNs, utcMs));
                } else {
                    pushByRc("power.instant", fields[2].nvmlReturn, kUnavailableValue, true);
                }
            } else {
                pushByRc("temp.memory", batchRc, kUnavailableValue, true);
                pushByRc("power.average", batchRc, kUnavailableValue, true);
                pushByRc("power.instant", batchRc, kUnavailableValue, true);
            }
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "temp.memory"), monoNs, utcMs));
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "power.average"), monoNs, utcMs));
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "power.instant"), monoNs, utcMs));
        }

        // 5. VRAM Memory Info (prefer v2; fallback to v1 without mixing reserved semantics)
        bool memHandled = false;
        if (api.deviceGetMemoryInfoV2 != nullptr) {
            nvml::nvmlMemory_v2_t mem2{};
            mem2.version = nvml::kNvmlMemoryV2;
            const auto rc2 = api.deviceGetMemoryInfoV2(dev, &mem2);
            if (rc2 == nvml::NVML_SUCCESS) {
                out.push_back(makeAvailableSample(
                    sensorIdFor(idx, "vram.total"), static_cast<double>(mem2.total) / kBytesPerMiB, monoNs, utcMs));
                out.push_back(makeAvailableSample(
                    sensorIdFor(idx, "vram.used"), static_cast<double>(mem2.used) / kBytesPerMiB, monoNs, utcMs));
                out.push_back(makeAvailableSample(
                    sensorIdFor(idx, "vram.free"), static_cast<double>(mem2.free) / kBytesPerMiB, monoNs, utcMs));
                out.push_back(makeAvailableSample(
                    sensorIdFor(idx, "vram.reserved"), static_cast<double>(mem2.reserved) / kBytesPerMiB, monoNs, utcMs));
                memHandled = true;
            } else if (!isMemoryV2CompatError(rc2) || api.deviceGetMemoryInfo == nullptr) {
                pushByRc("vram.total", rc2, kUnavailableValue);
                pushByRc("vram.used", rc2, kUnavailableValue);
                pushByRc("vram.free", rc2, kUnavailableValue);
                pushByRc("vram.reserved", rc2, kUnavailableValue);
                memHandled = true;
            }
        }

        if (!memHandled) {
            if (api.deviceGetMemoryInfo != nullptr) {
                nvml::nvmlMemory_t mem1{};
                const auto rc1 = api.deviceGetMemoryInfo(dev, &mem1);
                pushByRc("vram.total", rc1, static_cast<double>(mem1.total) / kBytesPerMiB);
                pushByRc("vram.used", rc1, static_cast<double>(mem1.used) / kBytesPerMiB);
                pushByRc("vram.free", rc1, static_cast<double>(mem1.free) / kBytesPerMiB);
                // v1 does not expose reserved VRAM separately; do not invent 0.
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "vram.reserved"), monoNs, utcMs));
            } else {
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "vram.total"), monoNs, utcMs));
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "vram.used"), monoNs, utcMs));
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "vram.free"), monoNs, utcMs));
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "vram.reserved"), monoNs, utcMs));
            }
        }

        // 6. Clocks (Graphics, SM, Memory, Video)
        auto sampleClock = [&](const char* suffix, nvml::nvmlClockType_t clockType) {
            if (api.deviceGetClockInfo != nullptr) {
                unsigned int mhz = 0;
                const auto rc = api.deviceGetClockInfo(dev, clockType, &mhz);
                pushByRc(suffix, rc, static_cast<double>(mhz));
            } else {
                out.push_back(makeUnavailableSample(sensorIdFor(idx, suffix), monoNs, utcMs));
            }
        };
        sampleClock("clock.graphics", nvml::NVML_CLOCK_GRAPHICS);
        sampleClock("clock.sm", nvml::NVML_CLOCK_SM);
        sampleClock("clock.memory", nvml::NVML_CLOCK_MEM);
        sampleClock("clock.video", nvml::NVML_CLOCK_VIDEO);

        // 7. Max Clocks (Graphics, Memory)
        auto sampleMaxClock = [&](const char* suffix, nvml::nvmlClockType_t clockType) {
            if (api.deviceGetMaxClockInfo != nullptr) {
                unsigned int mhz = 0;
                const auto rc = api.deviceGetMaxClockInfo(dev, clockType, &mhz);
                pushByRc(suffix, rc, static_cast<double>(mhz));
            } else {
                out.push_back(makeUnavailableSample(sensorIdFor(idx, suffix), monoNs, utcMs));
            }
        };
        sampleMaxClock("clock.graphics.max", nvml::NVML_CLOCK_GRAPHICS);
        sampleMaxClock("clock.memory.max", nvml::NVML_CLOCK_MEM);

        // 8. Power Usage & Enforced Power Limit
        if (api.deviceGetPowerUsage != nullptr) {
            unsigned int mw = 0;
            const auto rc = api.deviceGetPowerUsage(dev, &mw);
            pushByRc("power.usage", rc, static_cast<double>(mw) / kMilliwattsPerWatt);
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "power.usage"), monoNs, utcMs));
        }

        if (api.deviceGetEnforcedPowerLimit != nullptr) {
            unsigned int mw = 0;
            const auto rc = api.deviceGetEnforcedPowerLimit(dev, &mw);
            pushByRc("power.limit", rc, static_cast<double>(mw) / kMilliwattsPerWatt);
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "power.limit"), monoNs, utcMs));
        }

        // 9. Fan Speed (optional — laptop GPUs return NVML_ERROR_NOT_SUPPORTED)
        if (api.deviceGetFanSpeed != nullptr) {
            unsigned int pct = 0;
            const auto rc = api.deviceGetFanSpeed(dev, &pct);
            pushByRc("fan.speed", rc, static_cast<double>(pct), true);
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "fan.speed"), monoNs, utcMs));
        }

        // 10. PCIe Link Generation & Width
        if (api.deviceGetCurrPcieLinkGeneration != nullptr) {
            unsigned int gen = 0;
            const auto rc = api.deviceGetCurrPcieLinkGeneration(dev, &gen);
            pushByRc("pcie.gen", rc, static_cast<double>(gen));
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "pcie.gen"), monoNs, utcMs));
        }

        if (api.deviceGetCurrPcieLinkWidth != nullptr) {
            unsigned int width = 0;
            const auto rc = api.deviceGetCurrPcieLinkWidth(dev, &width);
            pushByRc("pcie.width", rc, static_cast<double>(width));
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "pcie.width"), monoNs, utcMs));
        }

        // 11. PCIe Throughput (TX / RX in KB/s)
        if (api.deviceGetPcieThroughput != nullptr) {
            unsigned int txKb = 0;
            const auto rcTx = api.deviceGetPcieThroughput(dev, nvml::NVML_PCIE_UTIL_TX_BYTES, &txKb);
            pushByRc("pcie.tx", rcTx, static_cast<double>(txKb));

            unsigned int rxKb = 0;
            const auto rcRx = api.deviceGetPcieThroughput(dev, nvml::NVML_PCIE_UTIL_RX_BYTES, &rxKb);
            pushByRc("pcie.rx", rcRx, static_cast<double>(rxKb));
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "pcie.tx"), monoNs, utcMs));
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "pcie.rx"), monoNs, utcMs));
        }

        // 12. Performance State (P0..P15; PSTATE_UNKNOWN = 32 -> Unavailable)
        if (api.deviceGetPerformanceState != nullptr) {
            nvml::nvmlPstates_t pstate = nvml::NVML_PSTATE_UNKNOWN;
            const auto rc = api.deviceGetPerformanceState(dev, &pstate);
            if (rc == nvml::NVML_SUCCESS && pstate != nvml::NVML_PSTATE_UNKNOWN) {
                out.push_back(makeAvailableSample(
                    sensorIdFor(idx, "pstate"), static_cast<double>(static_cast<int>(pstate)), monoNs, utcMs));
            } else if (rc == nvml::NVML_SUCCESS) {
                out.push_back(makeUnavailableSample(sensorIdFor(idx, "pstate"), monoNs, utcMs));
            } else {
                pushByRc("pstate", rc, kUnavailableValue);
            }
        } else {
            out.push_back(makeUnavailableSample(sensorIdFor(idx, "pstate"), monoNs, utcMs));
        }

        if (fatalSeen) {
            needsReinit = true;
        }
    }

    mutable std::mutex mutex;
    nvml::NvmlLibraryLoader loader;
    nvml::NvmlApiTable api;
    bool libraryLoaded{false};
    bool nvmlInitialized{false};
    bool initialized{false};
    bool needsReinit{false};
    Error lastInitError{ErrorCode::None, {}, 0, {}};
    std::vector<DeviceSlot> devices;
};

NvmlGpuProvider::NvmlGpuProvider()
    : impl_(std::make_unique<Impl>(createSystem32Loader())) {}

NvmlGpuProvider::NvmlGpuProvider(nvml::NvmlLibraryLoader customLoader)
    : impl_(std::make_unique<Impl>(std::move(customLoader))) {}

NvmlGpuProvider::~NvmlGpuProvider() = default;

std::string NvmlGpuProvider::id() const {
    return "nvml.gpu";
}

PrivilegeTier NvmlGpuProvider::tier() const {
    return PrivilegeTier::StandardUser;
}

bool NvmlGpuProvider::isAvailable() const {
    std::scoped_lock lock(impl_->mutex);
    return impl_->initialized && !impl_->devices.empty();
}

Result<std::vector<SensorDescriptor>> NvmlGpuProvider::enumerateSensors() {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->initialized || impl_->needsReinit) {
        if (impl_->needsReinit) {
            impl_->shutdownLocked();
        }
        auto initRes = impl_->initializeLocked();
        if (!initRes.hasValue()) {
            return Result<std::vector<SensorDescriptor>>::err(initRes.error());
        }
    }

    std::vector<SensorDescriptor> descriptors;
    descriptors.reserve(impl_->devices.size() * 25u);
    for (const auto& slot : impl_->devices) {
        appendGpuDescriptors(slot.index, descriptors);
    }
    return Result<std::vector<SensorDescriptor>>::ok(std::move(descriptors));
}

Result<std::vector<SensorSample>> NvmlGpuProvider::sample(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<SensorSample>>::err(Error{
            ErrorCode::Cancelled,
            "NVML telemetry sampling cancelled.",
            0,
            "stop_token requested before NVML sample"});
    }

    std::scoped_lock lock(impl_->mutex);
    if (!impl_->initialized || impl_->needsReinit) {
        if (impl_->needsReinit) {
            impl_->shutdownLocked();
        }
        auto initRes = impl_->initializeLocked();
        if (!initRes.hasValue()) {
            return Result<std::vector<SensorSample>>::err(initRes.error());
        }
    }

    const int64_t monoNs = nowMonotonicNs();
    const int64_t utcMs = nowUtcMs();

    std::vector<SensorSample> samples;
    samples.reserve(impl_->devices.size() * 25u);
    for (const auto& slot : impl_->devices) {
        if (stopToken.stop_requested()) {
            return Result<std::vector<SensorSample>>::err(Error{
                ErrorCode::Cancelled,
                "NVML telemetry sampling cancelled.",
                0,
                "stop_token requested during NVML device loop"});
        }
        impl_->sampleDeviceLocked(slot, monoNs, utcMs, samples);
    }

    return Result<std::vector<SensorSample>>::ok(std::move(samples));
}

void NvmlGpuProvider::shutdown() {
    std::scoped_lock lock(impl_->mutex);
    impl_->shutdownLocked();
}

std::vector<NvmlGpuDeviceInfo> NvmlGpuProvider::devices() const {
    std::scoped_lock lock(impl_->mutex);
    std::vector<NvmlGpuDeviceInfo> out;
    out.reserve(impl_->devices.size());
    for (const auto& slot : impl_->devices) {
        out.push_back(slot.info);
    }
    return out;
}

} // namespace lcc
