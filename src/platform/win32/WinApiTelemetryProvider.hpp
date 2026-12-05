#pragma once

#include "lcc/contracts/ISensorProvider.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lcc {

/// Static DXGI 1.4 adapter inventory entry discovered by WinApiTelemetryProvider.
struct DxgiAdapterInfo {
    uint32_t index{0};
    std::string name; // UTF-8 adapter description
    uint32_t vendorId{0};
    uint32_t deviceId{0};
    uint64_t luid{0};
    uint64_t dedicatedVideoMemoryBytes{0};
    uint64_t sharedSystemMemoryBytes{0};
    bool isSoftware{false};
};

/// Standard-user (`asInvoker`) Windows telemetry provider using:
/// - PDH with locale-independent English counters (`PdhAddEnglishCounterW`):
///   CPU, PhysicalDisk, Network Interface, GPU Engine, GPU Adapter Memory
/// - `GlobalMemoryStatusEx`
/// - DXGI 1.4 (`IDXGIFactory4` / `IDXGIAdapter3`) adapter inventory & process budget
/// - `GetSystemPowerStatus`
/// - `CallNtPowerInformation(ProcessorInformation)`
class WinApiTelemetryProvider final : public ISensorProvider {
public:
    WinApiTelemetryProvider();
    ~WinApiTelemetryProvider() override;

    WinApiTelemetryProvider(const WinApiTelemetryProvider&) = delete;
    WinApiTelemetryProvider& operator=(const WinApiTelemetryProvider&) = delete;
    WinApiTelemetryProvider(WinApiTelemetryProvider&&) = delete;
    WinApiTelemetryProvider& operator=(WinApiTelemetryProvider&&) = delete;

    // ISensorProvider
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] PrivilegeTier tier() const override;
    [[nodiscard]] bool isAvailable() const override;
    Result<std::vector<SensorDescriptor>> enumerateSensors() override;
    Result<std::vector<SensorSample>> sample(std::stop_token stopToken) override;

    /// Returns the discovered DXGI 1.4 adapter inventory (thread-safe snapshot).
    [[nodiscard]] std::vector<DxgiAdapterInfo> dxgiAdapters() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc
