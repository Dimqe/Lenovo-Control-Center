#pragma once

#include "lcc/contracts/ILauncherProvider.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockLauncherProvider : public ILauncherProvider {
public:
    MOCK_METHOD(std::string, providerId, (), (const, override));
    MOCK_METHOD(Result<std::vector<LauncherItem>>, collectItems, (std::stop_token stopToken), (override));
    MOCK_METHOD(Result<void>, executeItem, (const LauncherItem& item, bool runElevated), (override));
};

} // namespace lcc::mocks
