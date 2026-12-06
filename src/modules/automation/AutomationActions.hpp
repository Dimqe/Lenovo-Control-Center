#pragma once

#include "AutomationInterfaces.hpp"
#include "AutomationTriggers.hpp"
#include "ProtectedProcessGuard.hpp"
#include "lcc/contracts/IAutomationAction.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/services/ActionCoordinator.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace lcc::automation {

/// Shared epsilon for WASAPI float scalar volume VerifyFirst comparison (RS-09).
inline constexpr float kAudioVolumeVerifyEpsilon = 0.015f;

// ============================================================================
// 1. PowerPlanAction + PowerPlanRollbackHandler ("power_plan")
// ============================================================================

class PowerPlanAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "power_plan";
    static constexpr std::string_view kAuditAction = "automation.power_plan";

    PowerPlanAction(
        std::shared_ptr<IPowerPlanAdapter> adapter,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    std::shared_ptr<IPowerPlanAdapter> adapter_;
    std::shared_ptr<ActionCoordinator> coordinator_;
};

class PowerPlanRollbackHandler final : public IRollbackHandler {
public:
    explicit PowerPlanRollbackHandler(std::shared_ptr<IPowerPlanAdapter> adapter);

    [[nodiscard]] std::string supportedAction() const override {
        return std::string(PowerPlanAction::kAuditAction);
    }
    [[nodiscard]] Result<void> verifyCanRollback(const AuditEntry& entry) const override;
    [[nodiscard]] Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override;

private:
    std::shared_ptr<IPowerPlanAdapter> adapter_;
};

// ============================================================================
// 2. AudioVolumeAction + AudioVolumeRollbackHandler ("audio_volume", RS-09)
// ============================================================================

class AudioVolumeAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "audio_volume";
    static constexpr std::string_view kAuditAction = "automation.audio_volume";

    AudioVolumeAction(
        std::shared_ptr<IAudioAdapter> adapter,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    std::shared_ptr<IAudioAdapter> adapter_;
    std::shared_ptr<ActionCoordinator> coordinator_;
};

class AudioVolumeRollbackHandler final : public IRollbackHandler {
public:
    explicit AudioVolumeRollbackHandler(std::shared_ptr<IAudioAdapter> adapter);

    [[nodiscard]] std::string supportedAction() const override {
        return std::string(AudioVolumeAction::kAuditAction);
    }
    [[nodiscard]] Result<void> verifyCanRollback(const AuditEntry& entry) const override;
    [[nodiscard]] Result<void> rollback(const AuditEntry& entry, RollbackMode mode) override;

private:
    std::shared_ptr<IAudioAdapter> adapter_;
};

// ============================================================================
// 3. LaunchAppAction ("launch_app" — safe typed executable, no shell interpreters)
// ============================================================================

class LaunchAppAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "launch_app";
    static constexpr std::string_view kAuditAction = "automation.launch_app";

    LaunchAppAction(
        std::shared_ptr<IAutomationAppLauncher> launcher,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

    [[nodiscard]] static bool isAllowedExecutablePath(std::string_view pathUtf8) noexcept;

private:
    std::shared_ptr<IAutomationAppLauncher> launcher_;
    std::shared_ptr<ActionCoordinator> coordinator_;
};

// ============================================================================
// 4. CloseAppAction ("close_app" — ProtectedProcessGuard + (PID + CreationTime))
// ============================================================================

class CloseAppAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "close_app";
    static constexpr std::string_view kAuditAction = "automation.close_app";

    CloseAppAction(
        std::shared_ptr<IProcessAdapter> processAdapter,
        processes::ProtectedProcessGuard guard,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    std::shared_ptr<IProcessAdapter> processAdapter_;
    processes::ProtectedProcessGuard guard_;
    std::shared_ptr<ActionCoordinator> coordinator_;
};

// ============================================================================
// 5. ToastAction ("toast")
// ============================================================================

using ToastDispatchCallback = std::function<void(const std::string& title, const std::string& message)>;

class ToastAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "toast";

    explicit ToastAction(ToastDispatchCallback onToast = nullptr);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    ToastDispatchCallback onToast_;
};

// ============================================================================
// 6. MacroAction ("macro" — opt-in SendInput with MacroRecursionGuard)
// ============================================================================

class MacroAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "macro";
    static constexpr std::string_view kAuditAction = "automation.macro";
    static constexpr size_t kMaxMacroSteps = 64u;
    static constexpr uint32_t kMaxStepDelayMs = 5000u;

    MacroAction(
        std::shared_ptr<IMacroSender> sender,
        std::shared_ptr<MacroRecursionGuard> recursionGuard,
        bool optInEnabled = false,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr);

    void setOptInEnabled(bool enabled) noexcept { optInEnabled_.store(enabled, std::memory_order_release); }
    [[nodiscard]] bool isOptInEnabled() const noexcept { return optInEnabled_.load(std::memory_order_acquire); }

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    std::shared_ptr<IMacroSender> sender_;
    std::shared_ptr<MacroRecursionGuard> recursionGuard_;
    std::atomic<bool> optInEnabled_{false};
    std::shared_ptr<ActionCoordinator> coordinator_;
};

// ============================================================================
// 7. PowerShellAction ("powershell" — SHA-256 content approval + Job Object)
// ============================================================================

class PowerShellAction final : public IAutomationAction {
public:
    static constexpr std::string_view kActionType = "powershell";
    static constexpr std::string_view kAuditAction = "automation.powershell";

    PowerShellAction(
        std::shared_ptr<IScriptJobRunner> jobRunner,
        std::shared_ptr<ActionCoordinator> coordinator = nullptr,
        ScriptOutputCallback outputObserver = nullptr);

    void setOutputObserver(ScriptOutputCallback observer);

    [[nodiscard]] std::string actionType() const override { return std::string(kActionType); }
    [[nodiscard]] Result<ActionPreview> preview(const ActionConfig& cfg) const override;
    [[nodiscard]] Result<void> execute(const ActionConfig& cfg, std::stop_token stopToken) override;

private:
    std::shared_ptr<IScriptJobRunner> jobRunner_;
    std::shared_ptr<ActionCoordinator> coordinator_;
    mutable std::mutex observerMutex_;
    ScriptOutputCallback outputObserver_;
};

} // namespace lcc::automation
