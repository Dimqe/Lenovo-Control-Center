#pragma once

#include "lcc/contracts/IAutomationAction.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockAutomationAction : public IAutomationAction {
public:
    MOCK_METHOD(std::string, actionType, (), (const, override));
    MOCK_METHOD(Result<ActionPreview>, preview, (const ActionConfig& cfg), (const, override));
    MOCK_METHOD(Result<void>, execute, (const ActionConfig& cfg, std::stop_token stopToken), (override));
};

} // namespace lcc::mocks
