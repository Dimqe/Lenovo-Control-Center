#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <functional>
#include <vector>

namespace lcc {

/// Contract for discovering installed games and monitoring game process sessions.
///
/// Callback & lifecycle guarantees:
/// - discoverInstalledGames() performs blocking filesystem I/O and MUST NOT be
///   called on the UI thread.
/// - `cb` is invoked on worker threads outside any internal detector mutexes.
/// - Once stopWatching() returns, no callback is currently executing and no
///   further callbacks will be invoked.
/// - Calling stopWatching() from inside `cb` MUST be safe and MUST NOT deadlock.
/// - All std::string values (including paths) are UTF-8 encoded.
class IGameDetector {
public:
    virtual ~IGameDetector() = default;
    virtual Result<std::vector<GameEntry>> discoverInstalledGames() = 0;
    virtual Result<void> startWatching(std::function<void(const GameSessionEvent&)> cb) = 0;
    virtual void stopWatching() = 0;
};

} // namespace lcc
