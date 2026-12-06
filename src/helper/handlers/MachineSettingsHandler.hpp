#pragma once

#include "HelperServer.hpp"
#include "SettingsEngine.hpp"

#include <memory>

namespace lcc::helper {

/// Elevated Helper command handler for `settings.apply_machine_setting`.
///
/// Security guarantee (SECURITY.md §3, §5 / TASKS.md LCC-020):
/// Independently re-validates `settingId` against the curated HKLM-only whitelist,
/// rejects non-curated, HKCU, or Windows Security targets, and verifies primitive
/// value bounds inside `legion-helper.exe` without trusting UI payloads.
class MachineSettingsApplyHandler final : public IHelperCommandHandler {
public:
    explicit MachineSettingsApplyHandler(std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter);

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

private:
    std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter_;
};

/// Elevated Helper command handler for `settings.rollback_machine_setting`.
///
/// Independently re-validates `settingId` against the curated HKLM-only whitelist,
/// verifies live registry value against `expectedCurrentValue` when `overwriteConfirmed == false`
/// (returning `ErrorCode::RollbackConflict` on external change), and restores `restoreValue`.
class MachineSettingsRollbackHandler final : public IHelperCommandHandler {
public:
    explicit MachineSettingsRollbackHandler(std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter);

    [[nodiscard]] PrivilegedCommand supportedCommand() const noexcept override;
    [[nodiscard]] Result<std::string> execute(const lcc::ipc::ValidatedCommand& command) override;

private:
    std::shared_ptr<optimizer::IWindowsSettingsAdapter> adapter_;
};

} // namespace lcc::helper
