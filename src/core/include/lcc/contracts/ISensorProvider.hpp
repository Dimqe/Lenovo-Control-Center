#pragma once

#include "lcc/contracts/Result.hpp"
#include "lcc/contracts/TelemetryTypes.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace lcc {

/// Contract for isolated telemetry sensor providers (PDH, DXGI, NVML, SensorBridge).
///
/// Threading & safety:
/// - enumerateSensors() and sample() execute on isolated worker threads (never
///   on the UI thread) and MUST honor stopToken.
/// - Slow or hanging providers are isolated by the hub's watchdog (1500 ms) and
///   circuit breaker.
/// - All std::string values are UTF-8 encoded.
class ISensorProvider {
public:
    virtual ~ISensorProvider() = default;
    virtual std::string id() const = 0;
    virtual PrivilegeTier tier() const = 0;
    virtual bool isAvailable() const = 0;
    virtual Result<std::vector<SensorDescriptor>> enumerateSensors() = 0;
    virtual Result<std::vector<SensorSample>> sample(std::stop_token stopToken) = 0;
};

} // namespace lcc
