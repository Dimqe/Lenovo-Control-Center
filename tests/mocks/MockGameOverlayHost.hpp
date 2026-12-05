#pragma once

#include "lcc/contracts/IGameOverlayHost.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockGameOverlayHost : public IGameOverlayHost {
public:
    MOCK_METHOD(Result<void>, show, (const HudConfig& config), (override));
    MOCK_METHOD(void, updateMetrics, (const HudMetricsSnapshot& snapshot), (override));
    MOCK_METHOD(void, hide, (), (override));
    MOCK_METHOD(bool, isVisible, (), (const, override));
};

} // namespace lcc::mocks
