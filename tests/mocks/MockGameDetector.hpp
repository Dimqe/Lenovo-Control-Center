#pragma once

#include "lcc/contracts/IGameDetector.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockGameDetector : public IGameDetector {
public:
    MOCK_METHOD(Result<std::vector<GameEntry>>, discoverInstalledGames, (), (override));
    MOCK_METHOD(Result<void>, startWatching, (std::function<void(const GameSessionEvent&)> cb), (override));
    MOCK_METHOD(void, stopWatching, (), (override));
};

} // namespace lcc::mocks
