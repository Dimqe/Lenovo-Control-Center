#pragma once

#include "AutomationInterfaces.hpp"
#include "GameDetector.hpp"
#include "GameProfileLifecycle.hpp"
#include "PresentMonProvider.hpp"
#include "SessionStatsService.hpp"
#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/IGameOverlayHost.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc::app {

/// Layer 2 ViewModel for GamingPage.qml (TASKS.md LCC-027).
///
/// Bridges Layer 3 `GameDetector`, `GameProfileLifecycle`, `GameSessionAnalytics`
/// (`SessionStatsService`), and Layer 4 `IGameOverlayHost` (`HudOverlayWindow`):
/// - Persists custom game entries and per-game/default gaming profiles atomically to
///   `%LOCALAPPDATA%\LegionControlCenter\profiles\gaming.json` with `.corrupt.bak` fallback.
/// - Strictly enforces RS-09 VERIFIED (DECIDED): public WASAPI volume/mute only (zero
///   default audio device switching).
/// - Honestly displays `Unavailable` / `--` when PresentMon FPS/frametime is `NaN`.
/// - Marshals all background callbacks to the Qt GUI thread via `Qt::QueuedConnection`
///   and provides deterministic `shutdown()`.
class GamingViewModel final : public QObject {
    Q_OBJECT

    // Library & selection
    Q_PROPERTY(QVariantList games READ games NOTIFY gamesChanged)
    Q_PROPERTY(QString selectedGameId READ selectedGameId NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedGameTitle READ selectedGameTitle NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedGameSource READ selectedGameSource NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedGameInstallDir READ selectedGameInstallDir NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedGameExecutables READ selectedGameExecutables NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedGameIsManual READ selectedGameIsManual NOTIFY selectionChanged)

    // Runtime & lifecycle status
    Q_PROPERTY(bool detectorRunning READ detectorRunning NOTIFY runtimeStateChanged)
    Q_PROPERTY(bool profileActive READ profileActive NOTIFY runtimeStateChanged)
    Q_PROPERTY(QString activeProfileName READ activeProfileName NOTIFY runtimeStateChanged)
    Q_PROPERTY(int activeGameCount READ activeGameCount NOTIFY runtimeStateChanged)
    Q_PROPERTY(bool hudPreviewVisible READ hudPreviewVisible NOTIFY runtimeStateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY runtimeStateChanged)

    // Available system options for profile editor (RS-09 compliant: no default device switching)
    Q_PROPERTY(QVariantList powerPlans READ powerPlans NOTIFY optionsChanged)
    Q_PROPERTY(QVariantList audioEndpoints READ audioEndpoints NOTIFY optionsChanged)

    // Selected game profile editor fields
    Q_PROPERTY(QString editPowerPlanGuid READ editPowerPlanGuid NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editApplyAudioVolume READ editApplyAudioVolume NOTIFY profileEditorChanged)
    Q_PROPERTY(int editAudioVolumePercent READ editAudioVolumePercent NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editApplyAudioMute READ editApplyAudioMute NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editAudioMuted READ editAudioMuted NOTIFY profileEditorChanged)
    Q_PROPERTY(QString editProcessPriority READ editProcessPriority NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudEnabled READ editHudEnabled NOTIFY profileEditorChanged)
    Q_PROPERTY(QString editHudPosition READ editHudPosition NOTIFY profileEditorChanged)
    Q_PROPERTY(double editHudOpacity READ editHudOpacity NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudShowCpu READ editHudShowCpu NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudShowGpu READ editHudShowGpu NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudShowRam READ editHudShowRam NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudShowFps READ editHudShowFps NOTIFY profileEditorChanged)
    Q_PROPERTY(bool editHudShowSessionTimer READ editHudShowSessionTimer NOTIFY profileEditorChanged)

    // PresentMon & session analytics
    Q_PROPERTY(bool presentMonAvailable READ presentMonAvailable NOTIFY analyticsChanged)
    Q_PROPERTY(QString presentMonStatusText READ presentMonStatusText NOTIFY analyticsChanged)
    Q_PROPERTY(QVariantMap globalSummary READ globalSummary NOTIFY analyticsChanged)
    Q_PROPERTY(QVariantList recentSessions READ recentSessions NOTIFY analyticsChanged)
    Q_PROPERTY(QVariantList sessionChartSeries READ sessionChartSeries NOTIFY analyticsChanged)

    // Feedback banner
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    GamingViewModel(
        std::shared_ptr<gaming::GameDetector> detector,
        std::shared_ptr<gaming::GameProfileLifecycle> lifecycle,
        std::shared_ptr<gaming::GameSessionAnalytics> analytics,
        std::shared_ptr<IGameOverlayHost> overlayHost,
        std::filesystem::path storagePath,
        std::shared_ptr<automation::IPowerPlanAdapter> powerPlanAdapter = nullptr,
        std::shared_ptr<automation::IAudioAdapter> audioAdapter = nullptr,
        std::shared_ptr<ITelemetryHub> telemetryHub = nullptr,
        QObject* parent = nullptr);

    ~GamingViewModel() override;

    GamingViewModel(const GamingViewModel&) = delete;
    GamingViewModel& operator=(const GamingViewModel&) = delete;

    /// Deterministic cleanup before AppController::shutdown(). Idempotent.
    void shutdown();

    /// Loads persisted manual games + profiles from `profiles/gaming.json` and syncs into
    /// `GameDetector` and `GameProfileLifecycle`.
    Q_INVOKABLE bool loadState();

    /// Discovers installed Steam/Epic games on a background worker thread and refreshes options.
    Q_INVOKABLE void refreshLibrary();

    /// Synchronous refresh of power plan & public WASAPI endpoint lists (read-only).
    Q_INVOKABLE void refreshSystemOptions();

    /// Reloads session history and per-game/global analytics from SQLite.
    Q_INVOKABLE void refreshAnalytics();

    // Library selection & custom game CRUD
    Q_INVOKABLE void selectGame(const QString& gameId);
    Q_INVOKABLE bool addCustomGame(
        const QString& title,
        const QString& executablePath,
        const QString& installDir = QString());
    Q_INVOKABLE bool removeCustomGame(const QString& gameId);

    // Per-game profile editor (RS-09 compliant: public WASAPI volume/mute only)
    Q_INVOKABLE bool saveSelectedGameProfile(
        const QString& powerPlanGuid,
        bool applyAudioVolume,
        int audioVolumePercent,
        bool applyAudioMute,
        bool audioMuted,
        const QString& processPriority,
        bool hudEnabled,
        const QString& hudPosition,
        double hudOpacity,
        bool hudShowCpu,
        bool hudShowGpu,
        bool hudShowRam,
        bool hudShowFps,
        bool hudShowSessionTimer);

    // Detector, manual profile activation/deactivation, and HUD preview
    Q_INVOKABLE bool startDetector();
    Q_INVOKABLE void stopDetector();
    Q_INVOKABLE bool activateProfileForSelectedGame();
    Q_INVOKABLE bool deactivateActiveProfile();
    Q_INVOKABLE void toggleHudPreview();

    /// Helper invoked by main.cpp / lifecycle when HUD state changes from background threads;
    /// marshals safely to GUI thread for `IGameOverlayHost`.
    void handleHudStateFromLifecycle(bool enabled, const HudConfig& config);

    // Property getters
    [[nodiscard]] QVariantList games() const { return gamesVariant_; }
    [[nodiscard]] QString selectedGameId() const { return selectedGameId_; }
    [[nodiscard]] QString selectedGameTitle() const { return selectedGameTitle_; }
    [[nodiscard]] QString selectedGameSource() const { return selectedGameSource_; }
    [[nodiscard]] QString selectedGameInstallDir() const { return selectedGameInstallDir_; }
    [[nodiscard]] QString selectedGameExecutables() const { return selectedGameExecutables_; }
    [[nodiscard]] bool selectedGameIsManual() const noexcept { return selectedGameIsManual_; }

    [[nodiscard]] bool detectorRunning() const noexcept { return detectorRunning_; }
    [[nodiscard]] bool profileActive() const noexcept { return profileActive_; }
    [[nodiscard]] QString activeProfileName() const { return activeProfileName_; }
    [[nodiscard]] int activeGameCount() const noexcept { return activeGameCount_; }
    [[nodiscard]] bool hudPreviewVisible() const noexcept { return hudPreviewVisible_; }
    [[nodiscard]] bool busy() const noexcept { return busy_; }

    [[nodiscard]] QVariantList powerPlans() const { return powerPlansVariant_; }
    [[nodiscard]] QVariantList audioEndpoints() const { return audioEndpointsVariant_; }

    [[nodiscard]] QString editPowerPlanGuid() const { return editPowerPlanGuid_; }
    [[nodiscard]] bool editApplyAudioVolume() const noexcept { return editApplyAudioVolume_; }
    [[nodiscard]] int editAudioVolumePercent() const noexcept { return editAudioVolumePercent_; }
    [[nodiscard]] bool editApplyAudioMute() const noexcept { return editApplyAudioMute_; }
    [[nodiscard]] bool editAudioMuted() const noexcept { return editAudioMuted_; }
    [[nodiscard]] QString editProcessPriority() const { return editProcessPriority_; }
    [[nodiscard]] bool editHudEnabled() const noexcept { return editHudEnabled_; }
    [[nodiscard]] QString editHudPosition() const { return editHudPosition_; }
    [[nodiscard]] double editHudOpacity() const noexcept { return editHudOpacity_; }
    [[nodiscard]] bool editHudShowCpu() const noexcept { return editHudShowCpu_; }
    [[nodiscard]] bool editHudShowGpu() const noexcept { return editHudShowGpu_; }
    [[nodiscard]] bool editHudShowRam() const noexcept { return editHudShowRam_; }
    [[nodiscard]] bool editHudShowFps() const noexcept { return editHudShowFps_; }
    [[nodiscard]] bool editHudShowSessionTimer() const noexcept { return editHudShowSessionTimer_; }

    [[nodiscard]] bool presentMonAvailable() const noexcept { return presentMonAvailable_; }
    [[nodiscard]] QString presentMonStatusText() const { return presentMonStatusText_; }
    [[nodiscard]] QVariantMap globalSummary() const { return globalSummaryVariant_; }
    [[nodiscard]] QVariantList recentSessions() const { return recentSessionsVariant_; }
    [[nodiscard]] QVariantList sessionChartSeries() const { return sessionChartSeriesVariant_; }

    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

signals:
    void gamesChanged();
    void selectionChanged();
    void runtimeStateChanged();
    void optionsChanged();
    void profileEditorChanged();
    void analyticsChanged();
    void statusChanged();

private:
    bool saveStateToDisk() const;
    void rebuildGamesVariant();
    void loadProfileIntoEditor(const QString& gameId);
    void syncRuntimeStateFromLifecycle();
    void updateHudTick();
    HudMetricsSnapshot captureCurrentHudSnapshot() const;
    void setStatus(QString msg, bool isError);
    void joinDiscoveryWorker();

    std::shared_ptr<gaming::GameDetector> detector_;
    std::shared_ptr<gaming::GameProfileLifecycle> lifecycle_;
    std::shared_ptr<gaming::GameSessionAnalytics> analytics_;
    std::shared_ptr<IGameOverlayHost> overlayHost_;
    std::filesystem::path storagePath_;
    std::shared_ptr<automation::IPowerPlanAdapter> powerPlanAdapter_;
    std::shared_ptr<automation::IAudioAdapter> audioAdapter_;
    std::shared_ptr<ITelemetryHub> telemetryHub_;

    std::vector<GameEntry> discoveredGames_;
    std::vector<GameEntry> manualGames_;
    std::unordered_map<std::string, gaming::GamingProfileConfig> profilesByGameId_;
    std::unordered_map<std::string, gaming::GameAnalyticsSummary> perGameStats_;

    QVariantList gamesVariant_;
    QString selectedGameId_;
    QString selectedGameTitle_;
    QString selectedGameSource_;
    QString selectedGameInstallDir_;
    QString selectedGameExecutables_;
    bool selectedGameIsManual_{false};

    bool detectorRunning_{false};
    bool profileActive_{false};
    QString activeProfileName_;
    int activeGameCount_{0};
    bool hudPreviewVisible_{false};
    bool busy_{false};

    QVariantList powerPlansVariant_;
    QVariantList audioEndpointsVariant_;

    QString editPowerPlanGuid_;
    bool editApplyAudioVolume_{false};
    int editAudioVolumePercent_{80};
    bool editApplyAudioMute_{false};
    bool editAudioMuted_{false};
    QString editProcessPriority_{QStringLiteral("unchanged")};
    bool editHudEnabled_{false};
    QString editHudPosition_{QStringLiteral("top_left")};
    double editHudOpacity_{0.85};
    bool editHudShowCpu_{true};
    bool editHudShowGpu_{true};
    bool editHudShowRam_{true};
    bool editHudShowFps_{false};
    bool editHudShowSessionTimer_{true};

    bool presentMonAvailable_{false};
    QString presentMonStatusText_{QStringLiteral("Unavailable")};
    QVariantMap globalSummaryVariant_;
    QVariantList recentSessionsVariant_;
    QVariantList sessionChartSeriesVariant_;

    QString statusMessage_;
    bool statusIsError_{false};

    QTimer hudTimer_;
    int64_t sessionStartEpochMs_{0};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread discoveryWorker_;
    bool shutDown_{false};
};

} // namespace lcc::app
