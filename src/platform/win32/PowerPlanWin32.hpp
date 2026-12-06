#pragma once

#include "AutomationInterfaces.hpp"

namespace lcc::platform::win32 {

/// Layer 4 Windows Power Plan & Power Source adapter (`PowrProf.dll` + `GetSystemPowerStatus`).
/// Runs strictly under Standard User (`asInvoker`). No `<windows.h>` in header.
class PowerPlanWin32 final
    : public automation::IPowerPlanAdapter
    , public automation::IPowerSourceMonitor {
public:
    PowerPlanWin32() = default;
    ~PowerPlanWin32() override = default;

    [[nodiscard]] Result<std::vector<automation::PowerPlanInfo>> listPowerPlans() const override;
    [[nodiscard]] Result<std::string> activePowerPlanGuid() const override;
    [[nodiscard]] Result<void> setActivePowerPlan(std::string_view guid) override;

    [[nodiscard]] Result<automation::PowerLineState> readPowerLineState() const override;
};

} // namespace lcc::platform::win32
