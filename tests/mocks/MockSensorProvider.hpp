#pragma once

#include "lcc/contracts/ISensorProvider.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockSensorProvider : public ISensorProvider {
public:
    MOCK_METHOD(std::string, id, (), (const, override));
    MOCK_METHOD(PrivilegeTier, tier, (), (const, override));
    MOCK_METHOD(bool, isAvailable, (), (const, override));
    MOCK_METHOD(Result<std::vector<SensorDescriptor>>, enumerateSensors, (), (override));
    MOCK_METHOD(Result<std::vector<SensorSample>>, sample, (std::stop_token stopToken), (override));
};

} // namespace lcc::mocks
