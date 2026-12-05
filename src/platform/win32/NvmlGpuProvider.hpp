#pragma once

#include "lcc/contracts/ISensorProvider.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lcc {

namespace nvml {

#if defined(_WIN32)
#define LCC_NVML_CALL __cdecl
#else
#define LCC_NVML_CALL
#endif

struct nvmlDevice_st;
using nvmlDevice_t = nvmlDevice_st*;

enum nvmlReturn_t : int {
    NVML_SUCCESS = 0,
    NVML_ERROR_UNINITIALIZED = 1,
    NVML_ERROR_INVALID_ARGUMENT = 2,
    NVML_ERROR_NOT_SUPPORTED = 3,
    NVML_ERROR_NO_PERMISSION = 4,
    NVML_ERROR_ALREADY_INITIALIZED = 5,
    NVML_ERROR_NOT_FOUND = 6,
    NVML_ERROR_INSUFFICIENT_SIZE = 7,
    NVML_ERROR_INSUFFICIENT_POWER = 8,
    NVML_ERROR_DRIVER_NOT_LOADED = 9,
    NVML_ERROR_TIMEOUT = 10,
    NVML_ERROR_IRQ_ISSUE = 11,
    NVML_ERROR_LIBRARY_NOT_FOUND = 12,
    NVML_ERROR_FUNCTION_NOT_FOUND = 13,
    NVML_ERROR_CORRUPTED_INFOROM = 14,
    NVML_ERROR_GPU_IS_LOST = 15,
    NVML_ERROR_RESET_REQUIRED = 16,
    NVML_ERROR_OPERATING_SYSTEM = 17,
    NVML_ERROR_LIB_RM_VERSION_MISMATCH = 18,
    NVML_ERROR_IN_USE = 19,
    NVML_ERROR_MEMORY = 20,
    NVML_ERROR_NO_DATA = 21,
    NVML_ERROR_VGPU_ECC_NOT_SUPPORTED = 22,
    NVML_ERROR_INSUFFICIENT_RESOURCES = 23,
    NVML_ERROR_FREQ_NOT_SUPPORTED = 24,
    NVML_ERROR_ARGUMENT_VERSION_MISMATCH = 25,
    NVML_ERROR_DEPRECATED = 26,
    NVML_ERROR_NOT_READY = 27,
    NVML_ERROR_GPU_NOT_FOUND = 28,
    NVML_ERROR_INVALID_STATE = 29,
    NVML_ERROR_UNKNOWN = 999
};

enum nvmlTemperatureSensors_t : int {
    NVML_TEMPERATURE_GPU = 0
};

enum nvmlClockType_t : int {
    NVML_CLOCK_GRAPHICS = 0,
    NVML_CLOCK_SM = 1,
    NVML_CLOCK_MEM = 2,
    NVML_CLOCK_VIDEO = 3
};

enum nvmlPcieUtilCounter_t : int {
    NVML_PCIE_UTIL_TX_BYTES = 0,
    NVML_PCIE_UTIL_RX_BYTES = 1
};

enum nvmlPstates_t : int {
    NVML_PSTATE_0 = 0,
    NVML_PSTATE_1 = 1,
    NVML_PSTATE_2 = 2,
    NVML_PSTATE_3 = 3,
    NVML_PSTATE_4 = 4,
    NVML_PSTATE_5 = 5,
    NVML_PSTATE_6 = 6,
    NVML_PSTATE_7 = 7,
    NVML_PSTATE_8 = 8,
    NVML_PSTATE_9 = 9,
    NVML_PSTATE_10 = 10,
    NVML_PSTATE_11 = 11,
    NVML_PSTATE_12 = 12,
    NVML_PSTATE_13 = 13,
    NVML_PSTATE_14 = 14,
    NVML_PSTATE_15 = 15,
    NVML_PSTATE_UNKNOWN = 32
};

enum nvmlValueType_t : int {
    NVML_VALUE_TYPE_DOUBLE = 0,
    NVML_VALUE_TYPE_UNSIGNED_INT = 1,
    NVML_VALUE_TYPE_UNSIGNED_LONG = 2,
    NVML_VALUE_TYPE_UNSIGNED_LONG_LONG = 3,
    NVML_VALUE_TYPE_SIGNED_LONG_LONG = 4,
    NVML_VALUE_TYPE_SIGNED_INT = 5
};

union nvmlValue_t {
    double dVal;
    unsigned int uiVal;
    unsigned long ulVal;
    unsigned long long ullVal;
    signed long long sllVal;
    signed int siVal;
};

struct nvmlUtilization_t {
    unsigned int gpu;
    unsigned int memory;
};

struct nvmlMemory_t {
    unsigned long long total;
    unsigned long long free;
    unsigned long long used;
};

struct nvmlMemory_v2_t {
    unsigned int version;
    unsigned long long total;
    unsigned long long reserved;
    unsigned long long free;
    unsigned long long used;
};

inline constexpr unsigned int kNvmlMemoryV2 =
    static_cast<unsigned int>(sizeof(nvmlMemory_v2_t) | (2u << 24u));

struct nvmlFieldValue_t {
    unsigned int fieldId;
    unsigned int scopeId;
    long long timestamp;
    long long latencyUsec;
    nvmlValueType_t valueType;
    nvmlReturn_t nvmlReturn;
    nvmlValue_t value;
};

inline constexpr unsigned int kFieldDevMemoryTemp = 82u;
inline constexpr unsigned int kFieldDevPowerAverage = 185u;
inline constexpr unsigned int kFieldDevPowerInstant = 186u;

inline constexpr unsigned int kDriverVersionBufferSize = 80u;
inline constexpr unsigned int kDeviceNameBufferSize = 96u;

// Verified x64 Windows C ABI assertions (RS-04).
static_assert(sizeof(nvmlReturn_t) == 4);
static_assert(sizeof(nvmlTemperatureSensors_t) == 4);
static_assert(sizeof(nvmlClockType_t) == 4);
static_assert(sizeof(nvmlPcieUtilCounter_t) == 4);
static_assert(sizeof(nvmlPstates_t) == 4);
static_assert(sizeof(nvmlValueType_t) == 4);
static_assert(sizeof(nvmlValue_t) == 8 && alignof(nvmlValue_t) == 8);
static_assert(sizeof(nvmlUtilization_t) == 8 && alignof(nvmlUtilization_t) == 4);
static_assert(offsetof(nvmlUtilization_t, gpu) == 0);
static_assert(offsetof(nvmlUtilization_t, memory) == 4);
static_assert(sizeof(nvmlMemory_t) == 24 && alignof(nvmlMemory_t) == 8);
static_assert(offsetof(nvmlMemory_t, total) == 0);
static_assert(offsetof(nvmlMemory_t, free) == 8);
static_assert(offsetof(nvmlMemory_t, used) == 16);
static_assert(sizeof(nvmlMemory_v2_t) == 40 && alignof(nvmlMemory_v2_t) == 8);
static_assert(offsetof(nvmlMemory_v2_t, version) == 0);
static_assert(offsetof(nvmlMemory_v2_t, total) == 8);
static_assert(offsetof(nvmlMemory_v2_t, reserved) == 16);
static_assert(offsetof(nvmlMemory_v2_t, free) == 24);
static_assert(offsetof(nvmlMemory_v2_t, used) == 32);
static_assert(kNvmlMemoryV2 == 0x02000028u);
static_assert(sizeof(nvmlFieldValue_t) == 40 && alignof(nvmlFieldValue_t) == 8);
static_assert(offsetof(nvmlFieldValue_t, fieldId) == 0);
static_assert(offsetof(nvmlFieldValue_t, scopeId) == 4);
static_assert(offsetof(nvmlFieldValue_t, timestamp) == 8);
static_assert(offsetof(nvmlFieldValue_t, latencyUsec) == 16);
static_assert(offsetof(nvmlFieldValue_t, valueType) == 24);
static_assert(offsetof(nvmlFieldValue_t, nvmlReturn) == 28);
static_assert(offsetof(nvmlFieldValue_t, value) == 32);

using FnNvmlInitV2 = nvmlReturn_t(LCC_NVML_CALL*)();
using FnNvmlShutdown = nvmlReturn_t(LCC_NVML_CALL*)();
using FnNvmlErrorString = const char*(LCC_NVML_CALL*)(nvmlReturn_t);
using FnNvmlSystemGetDriverVersion = nvmlReturn_t(LCC_NVML_CALL*)(char*, unsigned int);
using FnNvmlDeviceGetCountV2 = nvmlReturn_t(LCC_NVML_CALL*)(unsigned int*);
using FnNvmlDeviceGetHandleByIndexV2 = nvmlReturn_t(LCC_NVML_CALL*)(unsigned int, nvmlDevice_t*);
using FnNvmlDeviceGetName = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, char*, unsigned int);
using FnNvmlDeviceGetUtilizationRates = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlUtilization_t*);
using FnNvmlDeviceGetMemoryInfo = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlMemory_t*);
using FnNvmlDeviceGetMemoryInfoV2 = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlMemory_v2_t*);
using FnNvmlDeviceGetTemperature = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlTemperatureSensors_t, unsigned int*);
using FnNvmlDeviceGetClockInfo = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlClockType_t, unsigned int*);
using FnNvmlDeviceGetMaxClockInfo = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlClockType_t, unsigned int*);
using FnNvmlDeviceGetPowerUsage = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, unsigned int*);
using FnNvmlDeviceGetEnforcedPowerLimit = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, unsigned int*);
using FnNvmlDeviceGetFanSpeed = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, unsigned int*);
using FnNvmlDeviceGetCurrPcieLinkGeneration = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, unsigned int*);
using FnNvmlDeviceGetCurrPcieLinkWidth = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, unsigned int*);
using FnNvmlDeviceGetPcieThroughput = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlPcieUtilCounter_t, unsigned int*);
using FnNvmlDeviceGetPerformanceState = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, nvmlPstates_t*);
using FnNvmlDeviceGetFieldValues = nvmlReturn_t(LCC_NVML_CALL*)(nvmlDevice_t, int, nvmlFieldValue_t*);

/// Dynamic function table for NVML. Required exports must be non-null; optional
/// exports may be null and degrade cleanly per-metric.
struct NvmlApiTable {
    // Required core exports
    FnNvmlInitV2 initV2{nullptr};
    FnNvmlShutdown shutdown{nullptr};
    FnNvmlDeviceGetCountV2 deviceGetCountV2{nullptr};
    FnNvmlDeviceGetHandleByIndexV2 deviceGetHandleByIndexV2{nullptr};

    // Optional exports
    FnNvmlErrorString errorString{nullptr};
    FnNvmlSystemGetDriverVersion systemGetDriverVersion{nullptr};
    FnNvmlDeviceGetName deviceGetName{nullptr};
    FnNvmlDeviceGetUtilizationRates deviceGetUtilizationRates{nullptr};
    FnNvmlDeviceGetMemoryInfo deviceGetMemoryInfo{nullptr};
    FnNvmlDeviceGetMemoryInfoV2 deviceGetMemoryInfoV2{nullptr};
    FnNvmlDeviceGetTemperature deviceGetTemperature{nullptr};
    FnNvmlDeviceGetClockInfo deviceGetClockInfo{nullptr};
    FnNvmlDeviceGetMaxClockInfo deviceGetMaxClockInfo{nullptr};
    FnNvmlDeviceGetPowerUsage deviceGetPowerUsage{nullptr};
    FnNvmlDeviceGetEnforcedPowerLimit deviceGetEnforcedPowerLimit{nullptr};
    FnNvmlDeviceGetFanSpeed deviceGetFanSpeed{nullptr};
    FnNvmlDeviceGetCurrPcieLinkGeneration deviceGetCurrPcieLinkGeneration{nullptr};
    FnNvmlDeviceGetCurrPcieLinkWidth deviceGetCurrPcieLinkWidth{nullptr};
    FnNvmlDeviceGetPcieThroughput deviceGetPcieThroughput{nullptr};
    FnNvmlDeviceGetPerformanceState deviceGetPerformanceState{nullptr};
    FnNvmlDeviceGetFieldValues deviceGetFieldValues{nullptr};

    [[nodiscard]] bool hasRequiredExports() const noexcept {
        return initV2 != nullptr
            && shutdown != nullptr
            && deviceGetCountV2 != nullptr
            && deviceGetHandleByIndexV2 != nullptr;
    }
};

/// Test seam for loading/unloading NVML without requiring physical hardware.
struct NvmlLibraryLoader {
    std::function<Result<NvmlApiTable>()> load;
    std::function<void()> unload;
};

} // namespace nvml

/// Static NVIDIA GPU descriptor discovered via NVML.
struct NvmlGpuDeviceInfo {
    uint32_t index{0};
    std::string name;          // UTF-8 device name
    std::string driverVersion; // UTF-8 driver version string
};

/// Standard-user (`asInvoker`) NVIDIA GPU telemetry provider backed by dynamically
/// loaded `nvml.dll` (`LOAD_LIBRARY_SEARCH_SYSTEM32`) using the RS-04 clean-room ABI.
class NvmlGpuProvider final : public ISensorProvider {
public:
    NvmlGpuProvider();
    explicit NvmlGpuProvider(nvml::NvmlLibraryLoader customLoader);
    ~NvmlGpuProvider() override;

    NvmlGpuProvider(const NvmlGpuProvider&) = delete;
    NvmlGpuProvider& operator=(const NvmlGpuProvider&) = delete;
    NvmlGpuProvider(NvmlGpuProvider&&) = delete;
    NvmlGpuProvider& operator=(NvmlGpuProvider&&) = delete;

    // ISensorProvider
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] PrivilegeTier tier() const override;
    [[nodiscard]] bool isAvailable() const override;
    Result<std::vector<SensorDescriptor>> enumerateSensors() override;
    Result<std::vector<SensorSample>> sample(std::stop_token stopToken) override;

    /// Explicitly releases NVML resources (safe to call repeatedly; destructor also calls this).
    void shutdown();

    /// Thread-safe snapshot of discovered NVIDIA GPUs.
    [[nodiscard]] std::vector<NvmlGpuDeviceInfo> devices() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc
