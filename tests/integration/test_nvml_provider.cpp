#include "NvmlGpuProvider.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <stop_token>
#include <string>
#include <unordered_map>

namespace {

using namespace lcc;
using namespace lcc::nvml;

struct MockNvmlState {
    int loadCount{0};
    int unloadCount{0};
    int initCount{0};
    int shutdownCount{0};

    nvmlReturn_t initRc{NVML_SUCCESS};
    nvmlReturn_t countRc{NVML_SUCCESS};
    unsigned int deviceCount{1};

    nvmlReturn_t utilRc{NVML_SUCCESS};
    nvmlUtilization_t util{42, 17};

    bool useMemV2{true};
    nvmlReturn_t memV2Rc{NVML_SUCCESS};
    nvmlMemory_v2_t memV2{
        kNvmlMemoryV2,
        8ULL * 1024ULL * 1024ULL * 1024ULL,
        256ULL * 1024ULL * 1024ULL,
        6ULL * 1024ULL * 1024ULL * 1024ULL,
        1792ULL * 1024ULL * 1024ULL};

    nvmlReturn_t memV1Rc{NVML_SUCCESS};
    nvmlMemory_t memV1{
        8ULL * 1024ULL * 1024ULL * 1024ULL,
        6ULL * 1024ULL * 1024ULL * 1024ULL,
        2048ULL * 1024ULL * 1024ULL};

    nvmlReturn_t tempRc{NVML_SUCCESS};
    unsigned int tempC{58};

    nvmlReturn_t clockRc{NVML_SUCCESS};
    nvmlReturn_t maxClockRc{NVML_SUCCESS};
    nvmlReturn_t powerRc{NVML_SUCCESS};
    unsigned int powerMw{45250};
    nvmlReturn_t powerLimitRc{NVML_SUCCESS};
    unsigned int powerLimitMw{115000};

    nvmlReturn_t fanRc{NVML_ERROR_NOT_SUPPORTED};
    unsigned int fanPct{0};

    nvmlReturn_t pcieGenRc{NVML_SUCCESS};
    unsigned int pcieGen{4};
    nvmlReturn_t pcieWidthRc{NVML_SUCCESS};
    unsigned int pcieWidth{8};
    nvmlReturn_t pcieThruRc{NVML_SUCCESS};
    unsigned int pcieTxKb{12000};
    unsigned int pcieRxKb{34000};

    nvmlReturn_t pstateRc{NVML_SUCCESS};
    nvmlPstates_t pstate{NVML_PSTATE_2};

    nvmlReturn_t fieldBatchRc{NVML_SUCCESS};
    nvmlReturn_t memTempFieldRc{NVML_ERROR_NOT_SUPPORTED};
    unsigned int memTempVal{0};
    nvmlReturn_t powerAvgFieldRc{NVML_SUCCESS};
    unsigned int powerAvgMw{44000};
    nvmlReturn_t powerInstFieldRc{NVML_SUCCESS};
    unsigned int powerInstMw{46500};

    bool failLoad{false};
    bool omitOptionalExports{false};
    bool omitMemV2Export{false};
    bool omitRequiredExport{false};
};

MockNvmlState* gState = nullptr;

nvmlReturn_t LCC_NVML_CALL mockInitV2() {
    ++gState->initCount;
    return gState->initRc;
}

nvmlReturn_t LCC_NVML_CALL mockShutdown() {
    ++gState->shutdownCount;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockDriverVer(char* buf, unsigned int len) {
    constexpr char kVer[] = "610.47";
    if (buf == nullptr || len < sizeof(kVer)) return NVML_ERROR_INVALID_ARGUMENT;
    std::memcpy(buf, kVer, sizeof(kVer));
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetCountV2(unsigned int* count) {
    if (count == nullptr) return NVML_ERROR_INVALID_ARGUMENT;
    if (gState->countRc != NVML_SUCCESS) return gState->countRc;
    *count = gState->deviceCount;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetHandleV2(unsigned int idx, nvmlDevice_t* dev) {
    if (dev == nullptr || idx >= gState->deviceCount) return NVML_ERROR_INVALID_ARGUMENT;
    *dev = reinterpret_cast<nvmlDevice_t>(static_cast<uintptr_t>(0x1000u + idx));
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetName(nvmlDevice_t, char* buf, unsigned int len) {
    constexpr char kName[] = "Mock RTX GPU";
    if (buf == nullptr || len < sizeof(kName)) return NVML_ERROR_INVALID_ARGUMENT;
    std::memcpy(buf, kName, sizeof(kName));
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetUtil(nvmlDevice_t, nvmlUtilization_t* u) {
    if (gState->utilRc != NVML_SUCCESS) return gState->utilRc;
    *u = gState->util;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetMemV1(nvmlDevice_t, nvmlMemory_t* m) {
    if (gState->memV1Rc != NVML_SUCCESS) return gState->memV1Rc;
    *m = gState->memV1;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetMemV2(nvmlDevice_t, nvmlMemory_v2_t* m) {
    if (m == nullptr || m->version != kNvmlMemoryV2) {
        return NVML_ERROR_ARGUMENT_VERSION_MISMATCH;
    }
    if (gState->memV2Rc != NVML_SUCCESS) return gState->memV2Rc;
    *m = gState->memV2;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetTemp(nvmlDevice_t, nvmlTemperatureSensors_t, unsigned int* t) {
    if (gState->tempRc != NVML_SUCCESS) return gState->tempRc;
    *t = gState->tempC;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetClock(nvmlDevice_t, nvmlClockType_t type, unsigned int* mhz) {
    if (gState->clockRc != NVML_SUCCESS) return gState->clockRc;
    switch (type) {
        case NVML_CLOCK_GRAPHICS: *mhz = 2100; break;
        case NVML_CLOCK_SM: *mhz = 2100; break;
        case NVML_CLOCK_MEM: *mhz = 8000; break;
        case NVML_CLOCK_VIDEO: *mhz = 1800; break;
        default: return NVML_ERROR_INVALID_ARGUMENT;
    }
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetMaxClock(nvmlDevice_t, nvmlClockType_t type, unsigned int* mhz) {
    if (gState->maxClockRc != NVML_SUCCESS) return gState->maxClockRc;
    *mhz = (type == NVML_CLOCK_MEM) ? 8001 : 3105;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPower(nvmlDevice_t, unsigned int* mw) {
    if (gState->powerRc != NVML_SUCCESS) return gState->powerRc;
    *mw = gState->powerMw;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPowerLimit(nvmlDevice_t, unsigned int* mw) {
    if (gState->powerLimitRc != NVML_SUCCESS) return gState->powerLimitRc;
    *mw = gState->powerLimitMw;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetFan(nvmlDevice_t, unsigned int* pct) {
    if (gState->fanRc != NVML_SUCCESS) return gState->fanRc;
    *pct = gState->fanPct;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPcieGen(nvmlDevice_t, unsigned int* gen) {
    if (gState->pcieGenRc != NVML_SUCCESS) return gState->pcieGenRc;
    *gen = gState->pcieGen;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPcieWidth(nvmlDevice_t, unsigned int* w) {
    if (gState->pcieWidthRc != NVML_SUCCESS) return gState->pcieWidthRc;
    *w = gState->pcieWidth;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPcieThru(nvmlDevice_t, nvmlPcieUtilCounter_t c, unsigned int* kb) {
    if (gState->pcieThruRc != NVML_SUCCESS) return gState->pcieThruRc;
    *kb = (c == NVML_PCIE_UTIL_TX_BYTES) ? gState->pcieTxKb : gState->pcieRxKb;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetPstate(nvmlDevice_t, nvmlPstates_t* p) {
    if (gState->pstateRc != NVML_SUCCESS) return gState->pstateRc;
    *p = gState->pstate;
    return NVML_SUCCESS;
}

nvmlReturn_t LCC_NVML_CALL mockGetFields(nvmlDevice_t, int count, nvmlFieldValue_t* fields) {
    if (gState->fieldBatchRc != NVML_SUCCESS) return gState->fieldBatchRc;
    for (int i = 0; i < count; ++i) {
        fields[i].valueType = NVML_VALUE_TYPE_UNSIGNED_INT;
        if (fields[i].fieldId == kFieldDevMemoryTemp) {
            fields[i].nvmlReturn = gState->memTempFieldRc;
            fields[i].value.uiVal = gState->memTempVal;
        } else if (fields[i].fieldId == kFieldDevPowerAverage) {
            fields[i].nvmlReturn = gState->powerAvgFieldRc;
            fields[i].value.uiVal = gState->powerAvgMw;
        } else if (fields[i].fieldId == kFieldDevPowerInstant) {
            fields[i].nvmlReturn = gState->powerInstFieldRc;
            fields[i].value.uiVal = gState->powerInstMw;
        } else {
            fields[i].nvmlReturn = NVML_ERROR_NOT_SUPPORTED;
        }
    }
    return NVML_SUCCESS;
}

NvmlLibraryLoader makeMockLoader(MockNvmlState& state) {
    gState = &state;
    NvmlLibraryLoader loader;
    loader.load = [&state]() -> Result<NvmlApiTable> {
        ++state.loadCount;
        if (state.failLoad) {
            return Result<NvmlApiTable>::err(Error{
                ErrorCode::UnsupportedHardware,
                "nvml.dll not found",
                126,
                "mock missing DLL"});
        }
        NvmlApiTable t;
        t.initV2 = &mockInitV2;
        t.shutdown = &mockShutdown;
        t.deviceGetCountV2 = &mockGetCountV2;
        t.deviceGetHandleByIndexV2 = state.omitRequiredExport ? nullptr : &mockGetHandleV2;

        if (!state.omitOptionalExports) {
            t.systemGetDriverVersion = &mockDriverVer;
            t.deviceGetName = &mockGetName;
            t.deviceGetUtilizationRates = &mockGetUtil;
            t.deviceGetMemoryInfo = &mockGetMemV1;
            t.deviceGetMemoryInfoV2 = state.omitMemV2Export ? nullptr : &mockGetMemV2;
            t.deviceGetTemperature = &mockGetTemp;
            t.deviceGetClockInfo = &mockGetClock;
            t.deviceGetMaxClockInfo = &mockGetMaxClock;
            t.deviceGetPowerUsage = &mockGetPower;
            t.deviceGetEnforcedPowerLimit = &mockGetPowerLimit;
            t.deviceGetFanSpeed = &mockGetFan;
            t.deviceGetCurrPcieLinkGeneration = &mockGetPcieGen;
            t.deviceGetCurrPcieLinkWidth = &mockGetPcieWidth;
            t.deviceGetPcieThroughput = &mockGetPcieThru;
            t.deviceGetPerformanceState = &mockGetPstate;
            t.deviceGetFieldValues = &mockGetFields;
        }
        return Result<NvmlApiTable>::ok(t);
    };
    loader.unload = [&state]() {
        ++state.unloadCount;
    };
    return loader;
}

std::unordered_map<std::string, SensorSample> indexSamples(const std::vector<SensorSample>& samples) {
    std::unordered_map<std::string, SensorSample> map;
    for (const auto& s : samples) {
        map.emplace(s.sensorId, s);
    }
    return map;
}

TEST(NvmlGpuProviderTest, MissingDllDegradesCleanly) {
    MockNvmlState state;
    state.failLoad = true;

    NvmlGpuProvider provider(makeMockLoader(state));
    EXPECT_EQ(provider.id(), "nvml.gpu");
    EXPECT_EQ(provider.tier(), PrivilegeTier::StandardUser);
    EXPECT_FALSE(provider.isAvailable());
    EXPECT_TRUE(provider.devices().empty());

    auto descRes = provider.enumerateSensors();
    ASSERT_FALSE(descRes.hasValue());
    EXPECT_EQ(descRes.error().code, ErrorCode::UnsupportedHardware);

    std::stop_source stop;
    auto sampleRes = provider.sample(stop.get_token());
    ASSERT_FALSE(sampleRes.hasValue());
    EXPECT_EQ(sampleRes.error().code, ErrorCode::UnsupportedHardware);
    EXPECT_EQ(state.initCount, 0);
    EXPECT_EQ(state.shutdownCount, 0);
}

TEST(NvmlGpuProviderTest, MissingRequiredExportFailsGracefully) {
    MockNvmlState state;
    state.omitRequiredExport = true;

    NvmlGpuProvider provider(makeMockLoader(state));
    EXPECT_FALSE(provider.isAvailable());
    EXPECT_EQ(state.initCount, 0);
    EXPECT_EQ(state.unloadCount, 1);
}

TEST(NvmlGpuProviderTest, MissingOptionalExportsDegradePerMetric) {
    MockNvmlState state;
    state.omitOptionalExports = true;

    NvmlGpuProvider provider(makeMockLoader(state));
    EXPECT_TRUE(provider.isAvailable());
    ASSERT_EQ(provider.devices().size(), 1u);
    EXPECT_EQ(provider.devices()[0].name, "NVIDIA GPU 0");

    std::stop_source stop;
    auto sampleRes = provider.sample(stop.get_token());
    ASSERT_TRUE(sampleRes.hasValue());
    EXPECT_EQ(sampleRes.value().size(), 25u);

    for (const auto& s : sampleRes.value()) {
        EXPECT_EQ(s.status, SensorAvailability::Unavailable) << s.sensorId;
        EXPECT_TRUE(std::isnan(s.value)) << s.sensorId << " must not invent zero";
    }
}

TEST(NvmlGpuProviderTest, InitFailureUnloadsWithoutCallingShutdown) {
    MockNvmlState state;
    state.initRc = NVML_ERROR_DRIVER_NOT_LOADED;

    NvmlGpuProvider provider(makeMockLoader(state));
    EXPECT_FALSE(provider.isAvailable());
    EXPECT_EQ(state.initCount, 1);
    EXPECT_EQ(state.shutdownCount, 0);
    EXPECT_EQ(state.unloadCount, 1);

    std::stop_source stop;
    auto res = provider.sample(stop.get_token());
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, ErrorCode::SystemApiFailed);
}

TEST(NvmlGpuProviderTest, UnsupportedOptionalMetricsDoNotInventZeros) {
    MockNvmlState state;
    state.fanRc = NVML_ERROR_NOT_SUPPORTED;
    state.memTempFieldRc = NVML_ERROR_NOT_SUPPORTED;
    state.pstate = NVML_PSTATE_UNKNOWN;

    NvmlGpuProvider provider(makeMockLoader(state));
    ASSERT_TRUE(provider.isAvailable());

    std::stop_source stop;
    auto res = provider.sample(stop.get_token());
    ASSERT_TRUE(res.hasValue());
    auto m = indexSamples(res.value());

    // Supported metrics are Available with accurate values
    EXPECT_EQ(m["gpu.nvml.0.utilization.gpu"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m["gpu.nvml.0.utilization.gpu"].value, 42.0);
    EXPECT_EQ(m["gpu.nvml.0.temp"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m["gpu.nvml.0.temp"].value, 58.0);
    EXPECT_EQ(m["gpu.nvml.0.power.usage"].status, SensorAvailability::Available);
    EXPECT_NEAR(m["gpu.nvml.0.power.usage"].value, 45.25, 1e-6);
    EXPECT_EQ(m["gpu.nvml.0.power.average"].status, SensorAvailability::Available);
    EXPECT_NEAR(m["gpu.nvml.0.power.average"].value, 44.0, 1e-6);
    EXPECT_EQ(m["gpu.nvml.0.power.instant"].status, SensorAvailability::Available);
    EXPECT_NEAR(m["gpu.nvml.0.power.instant"].value, 46.5, 1e-6);

    // Unsupported optional metrics are Unavailable with NaN
    for (const char* sid : {"gpu.nvml.0.temp.hotspot", "gpu.nvml.0.temp.memory", "gpu.nvml.0.fan.speed", "gpu.nvml.0.pstate"}) {
        ASSERT_TRUE(m.contains(sid)) << sid;
        EXPECT_EQ(m[sid].status, SensorAvailability::Unavailable) << sid;
        EXPECT_TRUE(std::isnan(m[sid].value)) << sid;
    }
}

TEST(NvmlGpuProviderTest, MemoryV2FallbackToV1PreservesSemantics) {
    // Case 1: v2 returns version mismatch -> falls back to v1
    {
        MockNvmlState state;
        state.memV2Rc = NVML_ERROR_ARGUMENT_VERSION_MISMATCH;

        NvmlGpuProvider provider(makeMockLoader(state));
        std::stop_source stop;
        auto res = provider.sample(stop.get_token());
        ASSERT_TRUE(res.hasValue());
        auto m = indexSamples(res.value());

        EXPECT_EQ(m["gpu.nvml.0.vram.total"].status, SensorAvailability::Available);
        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.total"].value, 8192.0);
        EXPECT_EQ(m["gpu.nvml.0.vram.used"].status, SensorAvailability::Available);
        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.used"].value, 2048.0);
        EXPECT_EQ(m["gpu.nvml.0.vram.free"].status, SensorAvailability::Available);
        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.free"].value, 6144.0);
        EXPECT_EQ(m["gpu.nvml.0.vram.reserved"].status, SensorAvailability::Unavailable);
        EXPECT_TRUE(std::isnan(m["gpu.nvml.0.vram.reserved"].value));
    }

    // Case 2: v2 export missing -> falls back to v1
    {
        MockNvmlState state;
        state.omitMemV2Export = true;

        NvmlGpuProvider provider(makeMockLoader(state));
        std::stop_source stop;
        auto res = provider.sample(stop.get_token());
        ASSERT_TRUE(res.hasValue());
        auto m = indexSamples(res.value());

        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.used"].value, 2048.0);
        EXPECT_EQ(m["gpu.nvml.0.vram.reserved"].status, SensorAvailability::Unavailable);
    }

    // Case 3: v2 succeeds -> reports reserved and non-overlapping used
    {
        MockNvmlState state;
        NvmlGpuProvider provider(makeMockLoader(state));
        std::stop_source stop;
        auto res = provider.sample(stop.get_token());
        ASSERT_TRUE(res.hasValue());
        auto m = indexSamples(res.value());

        EXPECT_EQ(m["gpu.nvml.0.vram.reserved"].status, SensorAvailability::Available);
        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.reserved"].value, 256.0);
        EXPECT_DOUBLE_EQ(m["gpu.nvml.0.vram.used"].value, 1792.0);
    }
}

TEST(NvmlGpuProviderTest, PartialMetricFailureDoesNotInvalidateOtherMetrics) {
    MockNvmlState state;
    state.powerRc = NVML_ERROR_UNKNOWN;
    state.clockRc = NVML_ERROR_TIMEOUT;

    NvmlGpuProvider provider(makeMockLoader(state));
    std::stop_source stop;
    auto res = provider.sample(stop.get_token());
    ASSERT_TRUE(res.hasValue());
    auto m = indexSamples(res.value());

    EXPECT_EQ(m["gpu.nvml.0.power.usage"].status, SensorAvailability::ReadError);
    EXPECT_TRUE(std::isnan(m["gpu.nvml.0.power.usage"].value));
    EXPECT_EQ(m["gpu.nvml.0.clock.graphics"].status, SensorAvailability::ReadError);

    // Unaffected metrics remain valid
    EXPECT_EQ(m["gpu.nvml.0.temp"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m["gpu.nvml.0.temp"].value, 58.0);
    EXPECT_EQ(m["gpu.nvml.0.pcie.gen"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m["gpu.nvml.0.pcie.gen"].value, 4.0);
    EXPECT_EQ(m["gpu.nvml.0.pcie.width"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m["gpu.nvml.0.pcie.width"].value, 8.0);
}

TEST(NvmlGpuProviderTest, ShutdownAndRepeatedLifecycleAreSafe) {
    MockNvmlState state;
    {
        NvmlGpuProvider provider(makeMockLoader(state));
        EXPECT_TRUE(provider.isAvailable());
        EXPECT_EQ(state.initCount, 1);
        EXPECT_EQ(state.shutdownCount, 0);

        provider.shutdown();
        EXPECT_FALSE(provider.isAvailable());
        EXPECT_EQ(state.shutdownCount, 1);
        EXPECT_EQ(state.unloadCount, 1);

        // Idempotent second shutdown
        provider.shutdown();
        EXPECT_EQ(state.shutdownCount, 1);
        EXPECT_EQ(state.unloadCount, 1);

        // Re-initializes cleanly on next sample()
        std::stop_source stop;
        auto res = provider.sample(stop.get_token());
        ASSERT_TRUE(res.hasValue());
        EXPECT_TRUE(provider.isAvailable());
        EXPECT_EQ(state.initCount, 2);
        EXPECT_EQ(state.loadCount, 2);
    }
    EXPECT_EQ(state.shutdownCount, 2);
    EXPECT_EQ(state.unloadCount, 2);
}

TEST(NvmlGpuProviderTest, DeviceLostTriggersCleanRecoveryOnNextSample) {
    MockNvmlState state;
    NvmlGpuProvider provider(makeMockLoader(state));
    ASSERT_TRUE(provider.isAvailable());

    state.tempRc = NVML_ERROR_GPU_IS_LOST;
    std::stop_source stop;
    auto lostRes = provider.sample(stop.get_token());
    ASSERT_TRUE(lostRes.hasValue());
    auto m1 = indexSamples(lostRes.value());
    EXPECT_EQ(m1["gpu.nvml.0.temp"].status, SensorAvailability::ReadError);

    // Simulate driver recovery -> next sample reinitializes NVML cleanly
    state.tempRc = NVML_SUCCESS;
    state.tempC = 61;
    auto recRes = provider.sample(stop.get_token());
    ASSERT_TRUE(recRes.hasValue());
    auto m2 = indexSamples(recRes.value());
    EXPECT_EQ(m2["gpu.nvml.0.temp"].status, SensorAvailability::Available);
    EXPECT_DOUBLE_EQ(m2["gpu.nvml.0.temp"].value, 61.0);
    EXPECT_EQ(state.initCount, 2);
    EXPECT_EQ(state.shutdownCount, 1);
}

TEST(NvmlGpuProviderTest, StopTokenCancelsSampling) {
    MockNvmlState state;
    NvmlGpuProvider provider(makeMockLoader(state));
    std::stop_source stop;
    stop.request_stop();

    auto res = provider.sample(stop.get_token());
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, ErrorCode::Cancelled);
}

TEST(NvmlGpuProviderLiveTest, LiveSystemNvmlProbe) {
    NvmlGpuProvider provider;
    if (!provider.isAvailable()) {
        GTEST_SKIP() << "NVIDIA NVML or compatible GPU is not available on this host.";
    }

    auto devs = provider.devices();
    ASSERT_FALSE(devs.empty());
    EXPECT_FALSE(devs[0].name.empty());

    auto descRes = provider.enumerateSensors();
    ASSERT_TRUE(descRes.hasValue());
    EXPECT_GE(descRes.value().size(), 25u);

    std::stop_source stop;
    auto sampleRes = provider.sample(stop.get_token());
    ASSERT_TRUE(sampleRes.hasValue());
    auto m = indexSamples(sampleRes.value());

    // Core metrics expected on any live NVIDIA GPU
    EXPECT_EQ(m["gpu.nvml.0.temp"].status, SensorAvailability::Available);
    EXPECT_GT(m["gpu.nvml.0.temp"].value, 0.0);
    EXPECT_EQ(m["gpu.nvml.0.vram.total"].status, SensorAvailability::Available);
    EXPECT_GT(m["gpu.nvml.0.vram.total"].value, 0.0);
    EXPECT_EQ(m["gpu.nvml.0.clock.graphics"].status, SensorAvailability::Available);
    EXPECT_EQ(m["gpu.nvml.0.pcie.gen"].status, SensorAvailability::Available);
    EXPECT_EQ(m["gpu.nvml.0.pstate"].status, SensorAvailability::Available);

    // Hotspot is explicitly Unavailable per RS-04
    EXPECT_EQ(m["gpu.nvml.0.temp.hotspot"].status, SensorAvailability::Unavailable);
    EXPECT_TRUE(std::isnan(m["gpu.nvml.0.temp.hotspot"].value));
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
