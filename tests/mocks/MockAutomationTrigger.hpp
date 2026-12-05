#pragma once

#include "lcc/contracts/IAutomationTrigger.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockAutomationTrigger : public IAutomationTrigger {
public:
    MOCK_METHOD(std::string, triggerType, (), (const, override));
    MOCK_METHOD(Result<void>, start, (std::function<void(const TriggerEvent&)> onFire), (override));
    MOCK_METHOD(void, stop, (), (override));
};

} // namespace lcc::mocks
