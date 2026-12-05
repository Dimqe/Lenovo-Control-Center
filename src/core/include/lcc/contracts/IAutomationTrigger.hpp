#pragma once

#include "lcc/contracts/AutomationTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <functional>
#include <string>

namespace lcc {

/// Contract for automation event triggers.
///
/// Callback & lifecycle guarantees:
/// - onFire is invoked on worker threads outside any internal trigger mutexes.
/// - Once stop() returns, no onFire callback is currently executing and no
///   further callbacks will be invoked.
/// - Calling stop() from inside an onFire callback MUST be safe and MUST NOT
///   deadlock.
/// - All std::string values are UTF-8 encoded.
class IAutomationTrigger {
public:
    virtual ~IAutomationTrigger() = default;
    virtual std::string triggerType() const = 0;
    virtual Result<void> start(std::function<void(const TriggerEvent&)> onFire) = 0;
    virtual void stop() = 0;
};

} // namespace lcc
