#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/Result.hpp"

namespace lcc {

/// Contract for the anti-cheat-safe borderless click-through HUD overlay window.
///
/// Thread affinity:
/// - show(), updateMetrics(), hide(), and isVisible() MUST be called on the
///   overlay window's owning GUI thread. Worker threads must marshal snapshots
///   asynchronously before invoking updateMetrics().
class IGameOverlayHost {
public:
    virtual ~IGameOverlayHost() = default;
    virtual Result<void> show(const HudConfig& config) = 0;
    virtual void updateMetrics(const HudMetricsSnapshot& snapshot) = 0;
    virtual void hide() = 0;
    virtual bool isVisible() const = 0;
};

} // namespace lcc
