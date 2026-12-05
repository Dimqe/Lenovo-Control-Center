#pragma once

#include "DwmTitlebar.hpp"
#include "SingleInstanceGuard.hpp"
#include "TrayController.hpp"

#include "lcc/contracts/Result.hpp"
#include "lcc/services/ConfigManager.hpp"
#include "lcc/services/Database.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"

#include <QObject>

#include <filesystem>
#include <memory>

class QQuickWindow;

namespace lcc::app {

/// Layer 2 application orchestrator managing core service lifetimes, DWM titlebar integration,
/// system tray behavior, two-level Reduced Motion state, and deterministic shutdown order
/// (ARCHITECTURE.md §4.3).
class AppController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool reducedMotion READ reducedMotion NOTIFY reducedMotionChanged)
    Q_PROPERTY(bool systemAnimationsEnabled READ systemAnimationsEnabled NOTIFY reducedMotionChanged)
    Q_PROPERTY(int reducedMotionMode READ reducedMotionMode WRITE setReducedMotionMode NOTIFY reducedMotionChanged)
    Q_PROPERTY(bool closeToTray READ closeToTray WRITE setCloseToTray NOTIFY closeToTrayChanged)

public:
    enum class ReducedMotionMode {
        SystemDefault = 0,
        AlwaysOn = 1,
        AlwaysReduced = 2
    };
    Q_ENUM(ReducedMotionMode)

    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;

    /// Initializes Layer 3 core services (ConfigManager, Database, SqliteAuditRepository, EventBus).
    Result<void> initializeCoreServices(
        const std::filesystem::path& configPath = ConfigManager::defaultConfigPath(),
        const std::filesystem::path& dbPath = Database::defaultDatabasePath());

    /// Attaches DwmTitlebar, applies clamped initial geometry (1200x760 <= 90% work area),
    /// registers SingleInstanceGuard activation target, and optionally starts the system tray.
    bool attachWindow(
        QQuickWindow* window,
        platform::win32::SingleInstanceGuard* singleInstance = nullptr,
        bool enableTray = true);

    /// Deterministic ordered teardown before QGuiApplication exits. Idempotent.
    void shutdown();

    [[nodiscard]] bool isInitialized() const noexcept;
    [[nodiscard]] bool isShutDown() const noexcept;

    [[nodiscard]] bool reducedMotion() const noexcept;
    [[nodiscard]] bool systemAnimationsEnabled() const noexcept;
    [[nodiscard]] int reducedMotionMode() const noexcept;
    void setReducedMotionMode(int mode);

    [[nodiscard]] bool closeToTray() const noexcept;
    void setCloseToTray(bool enabled);

    /// Returns true if closing the main window should hide it to the tray instead of quitting.
    Q_INVOKABLE bool shouldHideOnClose() const noexcept;

    /// Brings the main window out of tray/minimized state and focuses it.
    Q_INVOKABLE void activateMainWindow();

    /// Toggles main window visibility (used by system tray click/menu).
    Q_INVOKABLE void toggleWindowVisibility();

    /// Requests full application exit (bypasses close-to-tray, runs ordered shutdown, quits Qt).
    Q_INVOKABLE void requestExit();

    [[nodiscard]] platform::win32::DwmTitlebar* dwmTitlebar() const noexcept;
    [[nodiscard]] TrayController* trayController() const noexcept;
    [[nodiscard]] ConfigManager* configManager() const noexcept;
    [[nodiscard]] std::shared_ptr<Database> database() const noexcept;
    [[nodiscard]] IAuditRepository* auditRepository() const noexcept;
    [[nodiscard]] EventBus* eventBus() const noexcept;

signals:
    void reducedMotionChanged();
    void closeToTrayChanged();
    void shutdownCompleted();

private:
    std::unique_ptr<ConfigManager> configManager_;
    std::shared_ptr<Database> database_;
    std::unique_ptr<SqliteAuditRepository> auditRepository_;
    std::unique_ptr<EventBus> eventBus_;
    std::unique_ptr<platform::win32::DwmTitlebar> dwmTitlebar_;
    std::unique_ptr<TrayController> trayController_;

    QQuickWindow* mainWindow_{nullptr};
    platform::win32::SingleInstanceGuard* singleInstance_{nullptr};

    ReducedMotionMode reducedMotionMode_{ReducedMotionMode::SystemDefault};
    bool closeToTray_{true};
    bool exitRequested_{false};
    bool initialized_{false};
    bool shutDown_{false};
};

} // namespace lcc::app
