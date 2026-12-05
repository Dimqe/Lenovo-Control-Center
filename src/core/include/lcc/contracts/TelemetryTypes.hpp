#pragma once

#include "lcc/contracts/Error.hpp"

#include <cstdint>
#include <string>

namespace lcc {

enum class PrivilegeTier { StandardUser, ElevatedHelper, OptionalSensorBridge };
enum class SensorCategory { Cpu, Gpu, Memory, Storage, Fan, Motherboard, Power, System };
enum class SensorAvailability { Available, Stale, ReadError, TimedOut, Unavailable };

/// All std::string fields in telemetry DTOs are UTF-8 encoded.
struct SensorDescriptor {
    std::string id;              // UTF-8 stable ID, e.g. "gpu.nvml.0.temp"
    std::string name;            // UTF-8 display name
    SensorCategory category{SensorCategory::System};
    std::string unit;            // UTF-8 unit: "°C", "MHz", "%", "W", "RPM", "MB/s"
    PrivilegeTier sourceTier{PrivilegeTier::StandardUser};
    bool supportsHistory{true};
};

struct SensorSample {
    std::string sensorId;            // UTF-8 sensor ID
    double value{0.0};
    int64_t monotonicTimestampNs{0}; // std::steady_clock for delta, stale & charts
    int64_t utcTimestampMs{0};       // std::system_clock for logs & SQLite sessions
    SensorAvailability status{SensorAvailability::Available};
    ErrorCode errorCode{ErrorCode::None};
};

struct ProviderHealth {
    std::string providerId;          // UTF-8 provider ID
    bool available{false};
    bool circuitOpen{false};
    uint32_t consecutiveTimeouts{0};
    int64_t lastSuccessMonotonicNs{0};
    ErrorCode lastError{ErrorCode::None};
};

} // namespace lcc
