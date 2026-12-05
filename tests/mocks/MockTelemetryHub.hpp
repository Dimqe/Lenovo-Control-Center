#pragma once

#include "lcc/contracts/ITelemetryHub.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockTelemetryHub : public ITelemetryHub {
public:
    MOCK_METHOD(void, registerProvider, (std::shared_ptr<ISensorProvider> provider), (override));
    MOCK_METHOD(std::vector<SensorDescriptor>, listSensors, (), (const, override));
    MOCK_METHOD(std::optional<SensorSample>, latest, (std::string_view sensorId), (const, override));
    MOCK_METHOD(std::vector<SensorSample>, history, (std::string_view sensorId, size_t maxSamples), (const, override));
    MOCK_METHOD(std::vector<ProviderHealth>, providerHealth, (), (const, override));
    MOCK_METHOD(uint64_t, subscribe, (std::function<void(const std::vector<SensorSample>&)> cb), (override));
    MOCK_METHOD(void, unsubscribe, (uint64_t subscriptionId), (override));
};

} // namespace lcc::mocks
