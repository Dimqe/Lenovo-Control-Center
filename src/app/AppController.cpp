#include "AppController.hpp"

#include "lcc/services/Logger.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QRect>
#include <QScreen>

namespace lcc::app {

AppController::AppController(QObject* parent)
    : QObject(parent)
    , dwmTitlebar_(std::make_unique<platform::win32::DwmTitlebar>(this))
    , trayController_(std::make_unique<TrayController>(this)) {
    connect(
        dwmTitlebar_.get(),
        &platform::win32::DwmTitlebar::systemAnimationsEnabledChanged,
        this,
        [this](bool) { emit reducedMotionChanged(); });

    connect(
        dwmTitlebar_.get(),
        &platform::win32::DwmTitlebar::activationRequested,
        this,
        &AppController::activateMainWindow);

    connect(
        trayController_.get(),
        &TrayController::toggleWindowRequested,
        this,
        &AppController::toggleWindowVisibility);

    connect(
        trayController_.get(),
        &TrayController::exitRequested,
        this,
        &AppController::requestExit);
}

AppController::~AppController() {
    shutdown();
}

Result<void> AppController::initializeCoreServices(
    const std::filesystem::path& configPath,
    const std::filesystem::path& dbPath) {
    if (initialized_ && !shutDown_) {
        return Result<void>::ok();
    }

    shutDown_ = false;
    exitRequested_ = false;

    configManager_ = std::make_unique<ConfigManager>(configPath);
    if (auto cfgRes = configManager_->load(); !cfgRes.hasValue()) {
        return cfgRes;
    }

    const AppConfig cfg = configManager_->config();
    reducedMotionMode_ = cfg.reducedMotion
        ? ReducedMotionMode::AlwaysReduced
        : ReducedMotionMode::SystemDefault;

    database_ = std::make_shared<Database>(dbPath);
    if (auto dbRes = database_->open(); !dbRes.hasValue()) {
        return dbRes;
    }

    auditRepository_ = std::make_unique<SqliteAuditRepository>(database_);
    eventBus_ = std::make_unique<EventBus>();
    initialized_ = true;

    emit reducedMotionChanged();

    if (auto log = Logger::get()) {
        log->info(
            "Core services initialized (schema_version={}, recovered_db={}, recovered_cfg={}, reduced_motion={})",
            database_->schemaVersion(),
            database_->recoveredFromCorrupt(),
            configManager_->recoveredFromCorrupt(),
            reducedMotion());
    }

    return Result<void>::ok();
}

bool AppController::attachWindow(
    QQuickWindow* window,
    platform::win32::SingleInstanceGuard* singleInstance,
    bool enableTray) {
    if (!window) {
        return false;
    }

    mainWindow_ = window;
    singleInstance_ = singleInstance;

    const uint32_t activationMsg = singleInstance_ ? singleInstance_->activationMessageId() : 0;
    if (!dwmTitlebar_->attach(window, activationMsg)) {
        if (auto log = Logger::get()) {
            log->warn("DwmTitlebar::attach returned false; continuing with fallback window frame");
        }
    }

    // Apply clamped initial logical geometry (1200x760 clamped to <= 90% of screen work area)
    // AFTER attaching DWM frameless styling so client area matches target logical dimensions.
    QScreen* screen = window->screen();
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        const QRect avail = screen->availableGeometry();
        const QSize initialSize =
            platform::win32::DwmTitlebar::computeInitialLogicalSize(avail.size());
        window->setMinimumSize(QSize(
            platform::win32::DwmTitlebar::kMinWidthLogical,
            platform::win32::DwmTitlebar::kMinHeightLogical));
        window->resize(initialSize);

        const int centeredX = avail.x() + (avail.width() - initialSize.width()) / 2;
        const int centeredY = avail.y() + (avail.height() - initialSize.height()) / 2;
        window->setPosition(centeredX, centeredY);
    }

    if (singleInstance_ && singleInstance_->isPrimary()) {
        if (auto regRes = singleInstance_->registerMainWindow(static_cast<uintptr_t>(window->winId()));
            !regRes.hasValue()) {
            if (auto log = Logger::get()) {
                log->warn("Failed to register primary window for single-instance activation: {}", regRes.error().message);
            }
        }
    }

    if (enableTray) {
        if (!trayController_->show(QStringLiteral("Legion Control Center"))) {
            if (auto log = Logger::get()) {
                log->warn("Failed to create Win32 system tray icon; disabling close-to-tray");
            }
            setCloseToTray(false);
        }
    } else {
        setCloseToTray(false);
    }

    return true;
}

void AppController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    exitRequested_ = true;

    if (auto log = Logger::get()) {
        log->info("Starting ordered AppController shutdown sequence");
    }

    // 1. Remove Win32 tray icon so no ghost icon persists after exit.
    if (trayController_) {
        trayController_->hide();
    }

    // 2. Detach native DWM event filter before QGuiApplication teardown.
    if (dwmTitlebar_) {
        dwmTitlebar_->detach();
    }

    // 3. Unregister single-instance window tag.
    if (singleInstance_) {
        singleInstance_->unregisterMainWindow();
    }

    // 4. Drain and shut down EventBus before closing SQLite database.
    if (eventBus_) {
        eventBus_->shutdown();
    }

    // 5. Release audit repository and close SQLite database (WAL truncate checkpoint).
    auditRepository_.reset();
    if (database_) {
        database_->close();
    }

    // 6. Release single-instance Named Mutex.
    if (singleInstance_) {
        singleInstance_->release();
        singleInstance_ = nullptr;
    }

    mainWindow_ = nullptr;
    initialized_ = false;
    emit shutdownCompleted();
}

bool AppController::isInitialized() const noexcept {
    return initialized_;
}

bool AppController::isShutDown() const noexcept {
    return shutDown_;
}

bool AppController::reducedMotion() const noexcept {
    switch (reducedMotionMode_) {
        case ReducedMotionMode::AlwaysOn:
            return false;
        case ReducedMotionMode::AlwaysReduced:
            return true;
        case ReducedMotionMode::SystemDefault:
            return !systemAnimationsEnabled();
    }
    return false;
}

bool AppController::systemAnimationsEnabled() const noexcept {
    return dwmTitlebar_ ? dwmTitlebar_->systemAnimationsEnabled() : true;
}

int AppController::reducedMotionMode() const noexcept {
    return static_cast<int>(reducedMotionMode_);
}

void AppController::setReducedMotionMode(int mode) {
    ReducedMotionMode parsed = ReducedMotionMode::SystemDefault;
    if (mode == static_cast<int>(ReducedMotionMode::AlwaysOn)) {
        parsed = ReducedMotionMode::AlwaysOn;
    } else if (mode == static_cast<int>(ReducedMotionMode::AlwaysReduced)) {
        parsed = ReducedMotionMode::AlwaysReduced;
    }

    if (reducedMotionMode_ != parsed) {
        reducedMotionMode_ = parsed;
        emit reducedMotionChanged();
    }
}

bool AppController::closeToTray() const noexcept {
    return closeToTray_;
}

void AppController::setCloseToTray(bool enabled) {
    if (closeToTray_ != enabled) {
        closeToTray_ = enabled;
        emit closeToTrayChanged();
    }
}

bool AppController::shouldHideOnClose() const noexcept {
    return closeToTray_ && !exitRequested_ && trayController_ && trayController_->isVisible();
}

void AppController::activateMainWindow() {
    if (!mainWindow_) {
        return;
    }
    if (!mainWindow_->isVisible()) {
        mainWindow_->show();
    }
    if (mainWindow_->windowState() & Qt::WindowMinimized) {
        mainWindow_->showNormal();
    }
    mainWindow_->raise();
    mainWindow_->requestActivate();
}

void AppController::toggleWindowVisibility() {
    if (!mainWindow_) {
        return;
    }
    if (mainWindow_->isVisible() && !(mainWindow_->windowState() & Qt::WindowMinimized)) {
        mainWindow_->hide();
    } else {
        activateMainWindow();
    }
}

void AppController::requestExit() {
    exitRequested_ = true;
    if (mainWindow_) {
        mainWindow_->close();
    }
    shutdown();
    if (auto* app = QCoreApplication::instance()) {
        app->quit();
    }
}

platform::win32::DwmTitlebar* AppController::dwmTitlebar() const noexcept {
    return dwmTitlebar_.get();
}

TrayController* AppController::trayController() const noexcept {
    return trayController_.get();
}

ConfigManager* AppController::configManager() const noexcept {
    return configManager_.get();
}

std::shared_ptr<Database> AppController::database() const noexcept {
    return database_;
}

IAuditRepository* AppController::auditRepository() const noexcept {
    return auditRepository_.get();
}

EventBus* AppController::eventBus() const noexcept {
    return eventBus_.get();
}

} // namespace lcc::app
