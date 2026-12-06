#pragma once

#include "AutomationActions.hpp"
#include "AutomationEngine.hpp"
#include "AutomationInterfaces.hpp"
#include "AutomationTriggers.hpp"
#include "HotkeyManager.hpp"
#include "ScriptApproval.hpp"

#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace lcc::app {

/// Factory creating a fresh IHotkeyBackend per hotkey-triggered rule (Layer 4 injects HotkeyWin32).
using HotkeyBackendFactory = std::function<std::shared_ptr<launcher::IHotkeyBackend>()>;

/// Layer 2 ViewModel for AutomationPage.qml (TASKS.md LCC-024).
///
/// Wraps Layer 3 `AutomationEngine` + `ScriptApproval` without duplicating domain logic:
/// - Profiles CRUD persisted atomically to `%LOCALAPPDATA%\LegionControlCenter\profiles\automation.json`
///   with `.corrupt.bak` recovery on malformed files.
/// - Rule Builder CRUD with live hotkey syntax/conflict checks.
/// - Mandatory PowerShell preview approval workflow (`approvedContentSha256`) with guaranteed
///   `clearApproval()` on external profile import AND automatic invalidation on any script edit.
/// - Coalesced UI-thread log streaming into Live Console + instant `stopRunningActions()`.
class AutomationViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString activeProfileId READ activeProfileId NOTIFY profilesChanged)
    Q_PROPERTY(int activeProfileIndex READ activeProfileIndex NOTIFY profilesChanged)
    Q_PROPERTY(QString activeProfileName READ activeProfileName NOTIFY profilesChanged)
    Q_PROPERTY(bool activeProfileEnabled READ activeProfileEnabled NOTIFY profilesChanged)
    Q_PROPERTY(QVariantList rules READ rules NOTIFY rulesChanged)

    Q_PROPERTY(bool engineRunning READ engineRunning NOTIFY runtimeStateChanged)
    Q_PROPERTY(bool actionExecuting READ actionExecuting NOTIFY runtimeStateChanged)
    Q_PROPERTY(bool macrosOptInEnabled READ macrosOptInEnabled WRITE setMacrosOptInEnabled NOTIFY macrosOptInChanged)

    Q_PROPERTY(QVariantList logEntries READ logEntries NOTIFY logsChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

    // Script Preview approval dialog state
    Q_PROPERTY(bool scriptPreviewOpen READ scriptPreviewOpen NOTIFY scriptPreviewChanged)
    Q_PROPERTY(QString scriptPreviewRuleId READ scriptPreviewRuleId NOTIFY scriptPreviewChanged)
    Q_PROPERTY(QString scriptPreviewRuleName READ scriptPreviewRuleName NOTIFY scriptPreviewChanged)
    Q_PROPERTY(QString scriptPreviewCode READ scriptPreviewCode NOTIFY scriptPreviewChanged)
    Q_PROPERTY(QString scriptPreviewSha256 READ scriptPreviewSha256 NOTIFY scriptPreviewChanged)

public:
    static constexpr int kMaxConsoleEntries = 500;

    AutomationViewModel(
        std::shared_ptr<automation::AutomationEngine> engine,
        std::filesystem::path storagePath,
        std::shared_ptr<automation::PowerShellAction> powerShellAction = nullptr,
        std::shared_ptr<automation::MacroAction> macroAction = nullptr,
        std::shared_ptr<automation::MacroRecursionGuard> recursionGuard = nullptr,
        std::shared_ptr<IProcessAdapter> processAdapter = nullptr,
        std::shared_ptr<automation::IPowerSourceMonitor> powerMonitor = nullptr,
        std::shared_ptr<ITelemetryHub> telemetryHub = nullptr,
        HotkeyBackendFactory hotkeyBackendFactory = nullptr,
        QObject* parent = nullptr);

    ~AutomationViewModel() override;

    AutomationViewModel(const AutomationViewModel&) = delete;
    AutomationViewModel& operator=(const AutomationViewModel&) = delete;

    void shutdown();

    /// Loads profiles from disk (`profiles/automation.json`). Creates a default profile if missing;
    /// backs up corrupt JSON to `.corrupt.bak`.
    Q_INVOKABLE bool loadProfiles();

    // Profiles CRUD
    Q_INVOKABLE bool createProfile(const QString& name);
    Q_INVOKABLE bool selectProfile(const QString& profileId);
    Q_INVOKABLE bool selectProfileByIndex(int index);
    Q_INVOKABLE bool renameActiveProfile(const QString& newName);
    Q_INVOKABLE bool setActiveProfileEnabled(bool enabled);
    Q_INVOKABLE bool deleteProfile(const QString& profileId);

    /// Exports active profile to JSON text (for clipboard/backup).
    Q_INVOKABLE QString exportActiveProfileJson() const;

    /// Imports an external profile JSON via Layer 3 `importExternalProfileJson()`.
    /// SECURITY INVARIANT: ALWAYS clears `approvedContentSha256` on every action and flags
    /// rules containing approval-gated actions (`powershell`) as `requiresReview = true`, `enabled = false`.
    Q_INVOKABLE bool importProfileJson(const QString& jsonText);

    // Rules CRUD & Hotkey Conflict Detection
    /// Returns empty string if hotkey is valid and available, otherwise returns human-readable conflict/error.
    Q_INVOKABLE QString validateRuleHotkey(const QString& hotkeySpec, const QString& ignoreRuleId = QString()) const;

    Q_INVOKABLE bool saveRule(
        const QString& ruleId,
        const QString& name,
        const QString& triggerType,
        const QString& triggerParamsJson,
        const QString& actionType,
        const QString& actionParamsJson,
        int cooldownMs,
        int timeoutMs,
        bool enabled);

    Q_INVOKABLE bool deleteRule(const QString& ruleId);
    Q_INVOKABLE bool setRuleEnabled(const QString& ruleId, bool enabled);

    // Mandatory Script Preview & SHA-256 Content Approval workflow
    Q_INVOKABLE bool requestScriptPreview(const QString& ruleId);
    Q_INVOKABLE bool confirmScriptApproval();
    Q_INVOKABLE void cancelScriptPreview();

    // Engine & Live Console Controls
    Q_INVOKABLE bool startEngine();
    Q_INVOKABLE void stopEngine();
    Q_INVOKABLE bool runRuleNow(const QString& ruleId);
    Q_INVOKABLE void stopRunningActions();
    Q_INVOKABLE void clearLogs();

    [[nodiscard]] QVariantList profiles() const { return profilesVariant_; }
    [[nodiscard]] QString activeProfileId() const { return activeProfileId_; }
    [[nodiscard]] int activeProfileIndex() const noexcept { return activeProfileIndex_; }
    [[nodiscard]] QString activeProfileName() const { return activeProfileName_; }
    [[nodiscard]] bool activeProfileEnabled() const noexcept { return activeProfileEnabled_; }
    [[nodiscard]] QVariantList rules() const { return rulesVariant_; }

    [[nodiscard]] bool engineRunning() const noexcept { return engineRunning_; }
    [[nodiscard]] bool actionExecuting() const noexcept { return actionExecuting_; }
    [[nodiscard]] bool macrosOptInEnabled() const noexcept;
    void setMacrosOptInEnabled(bool enabled);

    [[nodiscard]] QVariantList logEntries() const { return logEntries_; }
    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] bool scriptPreviewOpen() const noexcept { return scriptPreviewOpen_; }
    [[nodiscard]] QString scriptPreviewRuleId() const { return scriptPreviewRuleId_; }
    [[nodiscard]] QString scriptPreviewRuleName() const { return scriptPreviewRuleName_; }
    [[nodiscard]] QString scriptPreviewCode() const { return scriptPreviewCode_; }
    [[nodiscard]] QString scriptPreviewSha256() const { return scriptPreviewSha256_; }

    [[nodiscard]] bool recoveredFromCorrupt() const noexcept { return recoveredFromCorrupt_; }

signals:
    void profilesChanged();
    void rulesChanged();
    void runtimeStateChanged();
    void macrosOptInChanged();
    void logsChanged();
    void statusChanged();
    void scriptPreviewChanged();

private:
    bool saveProfilesToDisk() const;
    void syncActiveProfileToEngine();
    void rebuildTriggersForActiveProfile();
    void rebuildVariants();
    automation::AutomationProfile* findActiveProfileMutable();
    const automation::AutomationProfile* findActiveProfileConst() const;
    void appendLogEntryOnUiThread(const QString& level, const QString& source, const QString& message);
    void setStatus(QString msg, bool isError);
    void joinRunWorker();

    std::shared_ptr<automation::AutomationEngine> engine_;
    std::filesystem::path storagePath_;
    std::shared_ptr<automation::PowerShellAction> powerShellAction_;
    std::shared_ptr<automation::MacroAction> macroAction_;
    std::shared_ptr<automation::MacroRecursionGuard> recursionGuard_;
    std::shared_ptr<IProcessAdapter> processAdapter_;
    std::shared_ptr<automation::IPowerSourceMonitor> powerMonitor_;
    std::shared_ptr<ITelemetryHub> telemetryHub_;
    HotkeyBackendFactory hotkeyBackendFactory_;

    std::vector<automation::AutomationProfile> profiles_;
    QString activeProfileId_;
    int activeProfileIndex_{0};
    QString activeProfileName_;
    bool activeProfileEnabled_{true};
    QVariantList profilesVariant_;
    QVariantList rulesVariant_;

    bool engineRunning_{false};
    bool actionExecuting_{false};
    bool recoveredFromCorrupt_{false};

    QVariantList logEntries_;
    QString statusMessage_;
    bool statusIsError_{false};

    bool scriptPreviewOpen_{false};
    QString scriptPreviewRuleId_;
    QString scriptPreviewRuleName_;
    QString scriptPreviewCode_;
    QString scriptPreviewSha256_;

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread runWorker_;
    std::stop_source manualRunStop_;
    bool shutDown_{false};
};

} // namespace lcc::app
