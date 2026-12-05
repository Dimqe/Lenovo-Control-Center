#pragma once

#include "lcc/contracts/ISensorProvider.hpp"
#include "lcc/contracts/TelemetryTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace lcc {

/// Read/subscription contract for the central telemetry hub.
///
/// Callback & lifecycle guarantees:
/// - Subscription callbacks (`cb`) are invoked on worker threads outside any
///   internal hub mutexes.
/// - Once unsubscribe(subscriptionId) returns, that callback is neither
///   executing nor will it be invoked again.
/// - Calling unsubscribe() from inside a callback MUST be safe and MUST NOT
///   deadlock.
/// - All std::string / std::string_view sensor IDs are UTF-8 encoded.
///
/// Note: Lifecycle and polling-profile control (start/stop/setProfile) is
/// intentionally deferred to a separate service-level interface
/// (ITelemetryControl in src/core/include/lcc/services/) in LCC-009.
class ITelemetryHub {
public:
    virtual ~ITelemetryHub() = default;
    virtual void registerProvider(std::shared_ptr<ISensorProvider> provider) = 0;
    virtual std::vector<SensorDescriptor> listSensors() const = 0;
    virtual std::optional<SensorSample> latest(std::string_view sensorId) const = 0;
    virtual std::vector<SensorSample> history(std::string_view sensorId, size_t maxSamples) const = 0;
    virtual std::vector<ProviderHealth> providerHealth() const = 0;
    virtual uint64_t subscribe(std::function<void(const std::vector<SensorSample>&)> cb) = 0;
    virtual void unsubscribe(uint64_t subscriptionId) = 0;
};

} // namespace lcc
