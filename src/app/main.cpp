#include "AppController.hpp"
#include "AppxAdapter.hpp"
#include "AuditViewModel.hpp"
#include "AutomationActions.hpp"
#include "AutomationEngine.hpp"
#include "AutomationTriggers.hpp"
#include "AutomationViewModel.hpp"
#include "BloatwareDetector.hpp"
#include "BuiltInCommandsProvider.hpp"
#include "CleanerService.hpp"
#include "CleanerViewModel.hpp"
#include "ConfirmDialogBridge.hpp"
#include "CpuTopologyReader.hpp"
#include "CustomCommandsProvider.hpp"
#include "DashboardViewModel.hpp"
#include "FrecencyRepository.hpp"
#include "GameDetector.hpp"
#include "GameProfileLifecycle.hpp"
#include "GamingViewModel.hpp"
#include "HardwareInventoryService.hpp"
#include "HardwareViewModel.hpp"
#include "HotkeyWin32.hpp"
#include "HudOverlayWindow.hpp"
#include "InstalledAppsProvider.hpp"
#include "LauncherIconProvider.hpp"
#include "LauncherService.hpp"
#include "LauncherViewModel.hpp"
#include "LccSvgIconProvider.hpp"
#include "LenovoWmiReader.hpp"
#include "MacroSenderWin32.hpp"
#include "NavigationController.hpp"
#include "NvmlGpuProvider.hpp"
#include "OptimizerViewModel.hpp"
#include "PowerPlanWin32.hpp"
#include "PowerShellJobRunner.hpp"
#include "PresentMonProvider.hpp"
#include "PresentMonWin32Adapter.hpp"
#include "ProcessSnapshotService.hpp"
#include "ProcessViewModel.hpp"
#include "ProcessWin32Adapter.hpp"
#include "ProtectedProcessGuard.hpp"
#include "SessionStatsService.hpp"
#include "SettingsEngine.hpp"
#include "ShellIconCache.hpp"
#include "SingleInstanceGuard.hpp"
#include "SmbiosReader.hpp"
#include "StartupService.hpp"
#include "StartupViewModel.hpp"
#include "StartupWin32Adapter.hpp"
#include "StorageAnalyzerService.hpp"
#include "StorageAnalyzerViewModel.hpp"
#include "StorageInfoProvider.hpp"
#include "StorageScannerWin32.hpp"
#include "TelemetryHub.hpp"
#include "TempCleanerWin32.hpp"
#include "TrustVerifierCache.hpp"
#include "WasapiAudioWin32.hpp"
#include "WinApiTelemetryProvider.hpp"
#include "WindowsSearchProvider.hpp"
#include "WindowsSettingsAdapter.hpp"

#include "lcc/services/ActionCoordinator.hpp"
#include "lcc/services/Logger.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

#include <chrono>

int main(int argc, char* argv[]) {
    const auto startupBegin = std::chrono::steady_clock::now();

    // Must be configured prior to QGuiApplication construction (DESIGN_SYSTEM.md §4, TASKS.md LCC-003).
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Legion Control Center"));
    app.setOrganizationName(QStringLiteral("LegionControlCenter"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    const QCommandLineOption smokeExitOption(
        QStringLiteral("smoke-exit"),
        QStringLiteral("Render first D3D11 frame, log cold-start metrics, and exit cleanly (automated verification)."));
    const QCommandLineOption startMinimizedOption(
        QStringLiteral("minimized"),
        QStringLiteral("Start hidden in the system tray."));
    parser.addOption(smokeExitOption);
    parser.addOption(startMinimizedOption);
    parser.process(app);

    const bool smokeExit = parser.isSet(smokeExitOption);
    const bool cliMinimized = parser.isSet(startMinimizedOption);

    (void)lcc::Logger::init();

    lcc::platform::win32::SingleInstanceGuard singleInstance;
    auto instanceRes = singleInstance.acquire();
    if (!instanceRes.hasValue()) {
        if (auto log = lcc::Logger::get()) {
            log->error("SingleInstanceGuard::acquire failed: {}", instanceRes.error().message);
        }
        lcc::Logger::shutdown();
        return 1;
    }

    if (!instanceRes.value()) {
        if (auto log = lcc::Logger::get()) {
            log->info("Secondary legion-ui instance detected; activating existing window and exiting");
        }
        (void)singleInstance.notifyExistingInstance();
        lcc::Logger::shutdown();
        return 0;
    }

    lcc::app::AppController controller;
    if (auto initRes = controller.initializeCoreServices(); !initRes.hasValue()) {
        if (auto log = lcc::Logger::get()) {
            log->critical("Core service initialization failed: {} ({})",
                initRes.error().message, initRes.error().context);
        }
        controller.shutdown();
        lcc::Logger::shutdown();
        return 1;
    }

    app.setQuitOnLastWindowClosed(smokeExit);

    Q_INIT_RESOURCE(resources);
    static const QString kBundledFonts[] = {
        QStringLiteral(":/fonts/Inter-Regular.ttf"),
        QStringLiteral(":/fonts/Inter-Medium.ttf"),
        QStringLiteral(":/fonts/Inter-SemiBold.ttf"),
        QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"),
        QStringLiteral(":/fonts/JetBrainsMono-Medium.ttf"),
        QStringLiteral(":/fonts/JetBrainsMono-SemiBold.ttf"),
    };
    for (const QString& fontPath : kBundledFonts) {
        if (QFontDatabase::addApplicationFont(fontPath) < 0) {
            if (auto log = lcc::Logger::get()) {
                log->warn("Failed to register bundled font resource: {}", fontPath.toStdString());
            }
        }
    }

    lcc::app::NavigationController navigationController;
    lcc::app::ConfirmDialogBridge confirmDialogBridge;

    // Non-owning shared_ptr aliases to AppController-owned services; auditViewModel is
    // explicitly reset prior to controller.shutdown() below.
    const std::shared_ptr<lcc::IAuditRepository> auditRepoAlias(
        controller.auditRepository(),
        [](lcc::IAuditRepository*) {});
    const std::shared_ptr<lcc::EventBus> eventBusAlias(
        controller.eventBus(),
        [](lcc::EventBus*) {});
    auto rollbackEngine = std::make_shared<lcc::RollbackEngine>(auditRepoAlias, eventBusAlias);
    auto auditViewModel = std::make_unique<lcc::app::AuditViewModel>(
        auditRepoAlias,
        rollbackEngine,
        eventBusAlias,
        &confirmDialogBridge);

    auto telemetryHub = std::make_shared<lcc::TelemetryHub>();
    auto winApiProvider = std::make_shared<lcc::WinApiTelemetryProvider>();
    auto nvmlProvider = std::make_shared<lcc::NvmlGpuProvider>();
    telemetryHub->registerProvider(winApiProvider);
    telemetryHub->registerProvider(nvmlProvider);
    (void)telemetryHub->start();

    QString gpuName;
    QString gpuDriverVersion;
    const auto nvmlDevs = nvmlProvider->devices();
    if (!nvmlDevs.empty()) {
        gpuName = QString::fromUtf8(nvmlDevs.front().name);
        gpuDriverVersion = QString::fromUtf8(nvmlDevs.front().driverVersion);
    }
    auto dashboardViewModel = std::make_unique<lcc::app::DashboardViewModel>(
        telemetryHub,
        gpuName,
        gpuDriverVersion,
        nvmlProvider->isAvailable());

    auto storageProvider = std::make_shared<lcc::platform::win32::StorageInfoProvider>();
    lcc::hardware::HardwareAdapters hwAdapters;
    hwAdapters.readSmbios = &lcc::platform::win32::SmbiosReader::readSystem;
    hwAdapters.readCpuTopology = &lcc::platform::win32::CpuTopologyReader::readSystem;
    hwAdapters.readStorage = [storageProvider]() { return storageProvider->readInventory(); };
    hwAdapters.readLenovoOem = &lcc::platform::win32::LenovoWmiReader::readStatus;
    auto hardwareService = std::make_shared<lcc::hardware::HardwareInventoryService>(std::move(hwAdapters));
    auto hardwareViewModel = std::make_unique<lcc::app::HardwareViewModel>(hardwareService);
    hardwareViewModel->refresh();

    auto trustVerifierCache = std::make_shared<lcc::platform::win32::TrustVerifierCache>();
    const uint32_t selfPid = static_cast<uint32_t>(QCoreApplication::applicationPid());
    lcc::processes::ProtectedProcessGuard adapterGuard(selfPid);
    lcc::processes::ProtectedProcessGuard serviceGuard(selfPid);
    auto processAdapter = std::make_shared<lcc::platform::win32::ProcessWin32Adapter>(
        std::move(adapterGuard));
    auto processService = std::make_shared<lcc::processes::ProcessSnapshotService>(
        processAdapter,
        std::move(serviceGuard),
        [trustVerifierCache](const std::string& exePath) {
            return trustVerifierCache->lookupOrEnqueue(exePath);
        });
    auto processViewModel = std::make_unique<lcc::app::ProcessViewModel>(
        processService,
        &confirmDialogBridge);
    if (!smokeExit) {
        processViewModel->startPolling();
    }

    auto actionCoordinator = std::make_shared<lcc::ActionCoordinator>(auditRepoAlias, eventBusAlias);

    auto startupAdapter = std::make_shared<lcc::platform::win32::StartupWin32Adapter>();
    auto startupService = std::make_shared<lcc::optimizer::StartupService>(
        startupAdapter,
        nullptr,
        auditRepoAlias);
    (void)rollbackEngine->registerHandler(
        std::make_shared<lcc::optimizer::StartupRollbackHandler>(startupAdapter, nullptr));
    auto startupViewModel = std::make_unique<lcc::app::StartupViewModel>(
        startupService,
        &confirmDialogBridge);

    auto cleanerAdapter = std::make_shared<lcc::platform::win32::TempCleanerWin32>();
    auto cleanerService = std::make_shared<lcc::optimizer::CleanerService>(
        cleanerAdapter,
        nullptr,
        actionCoordinator,
        auditRepoAlias);
    (void)rollbackEngine->registerHandler(
        std::make_shared<lcc::optimizer::CleanerRollbackHandler>(cleanerAdapter));
    auto cleanerViewModel = std::make_unique<lcc::app::CleanerViewModel>(
        cleanerService,
        &confirmDialogBridge);

    auto storageScannerAdapter = std::make_shared<lcc::platform::win32::StorageScannerWin32>();
    auto storageAnalyzerService = std::make_shared<lcc::optimizer::StorageAnalyzerService>(
        storageScannerAdapter);
    auto storageAnalyzerViewModel = std::make_unique<lcc::app::StorageAnalyzerViewModel>(
        storageAnalyzerService);

    auto settingsAdapter = std::make_shared<lcc::platform::win32::WindowsSettingsAdapter>();
    auto settingsEngine = std::make_shared<lcc::optimizer::SettingsEngine>(
        settingsAdapter,
        nullptr,
        actionCoordinator,
        auditRepoAlias);
    (void)rollbackEngine->registerHandler(
        std::make_shared<lcc::optimizer::SettingsRollbackHandler>(settingsAdapter, nullptr));

    auto appxAdapter = std::make_shared<lcc::platform::win32::AppxAdapter>();
    auto bloatwareDetector = std::make_shared<lcc::optimizer::BloatwareDetector>(
        appxAdapter,
        lcc::optimizer::defaultBloatwareRuleSet(),
        actionCoordinator,
        auditRepoAlias);
    auto optimizerViewModel = std::make_unique<lcc::app::OptimizerViewModel>(
        settingsEngine,
        bloatwareDetector,
        &confirmDialogBridge);

    // App Launcher Core + Pre-Warmed Palette ViewModel (LCC-021 / LCC-022)
    const std::shared_ptr<lcc::ConfigManager> configManagerAlias(
        controller.configManager(),
        [](lcc::ConfigManager*) {});
    auto shellIconCache = std::make_shared<lcc::platform::win32::ShellIconCache>();
    auto frecencyStore = std::make_shared<lcc::launcher::SqliteFrecencyStore>(
        controller.database()->databasePath());
    (void)frecencyStore->open();
    auto hotkeyWin32 = std::make_shared<lcc::platform::win32::HotkeyWin32>();
    auto launcherService = std::make_shared<lcc::launcher::LauncherService>(
        frecencyStore,
        hotkeyWin32,
        configManagerAlias);

    auto builtInCommandsProvider = std::make_shared<lcc::launcher::BuiltInCommandsProvider>();
    std::weak_ptr<lcc::launcher::LauncherService> weakLauncherService = launcherService;
    builtInCommandsProvider->setDefaultHandler(
        [&navigationController, &controller, weakLauncherService](std::string_view commandId) -> lcc::Result<void> {
            constexpr std::string_view kNavPrefix = "lcc.nav.";
            if (commandId.starts_with(kNavPrefix)) {
                const std::string_view route = commandId.substr(kNavPrefix.size());
                if (!navigationController.navigateTo(
                        QString::fromUtf8(route.data(), static_cast<qsizetype>(route.size())))) {
                    return lcc::Result<void>::err(lcc::Error{
                        .code = lcc::ErrorCode::NotFound,
                        .message = "Unknown Legion Control Center route.",
                        .win32Error = 0,
                        .context = "main::builtInCommandHandler",
                    });
                }
                controller.activateMainWindow();
                return lcc::Result<void>::ok();
            }
            if (commandId == "lcc.action.refresh_launcher") {
                if (auto svc = weakLauncherService.lock()) {
                    (void)svc->startAsyncRefresh();
                }
                return lcc::Result<void>::ok();
            }
            return lcc::Result<void>::err(lcc::Error{
                .code = lcc::ErrorCode::NotFound,
                .message = "Unsupported built-in command.",
                .win32Error = 0,
                .context = "main::builtInCommandHandler",
            });
        });

    auto installedAppsProvider = std::make_shared<lcc::platform::win32::InstalledAppsProvider>(shellIconCache);
    const auto customCommandsPath =
        controller.configManager()->configPath().parent_path() / "profiles" / "custom_commands.json";
    auto customCommandsProvider = std::make_shared<lcc::launcher::CustomCommandsProvider>(
        customCommandsPath,
        installedAppsProvider);
    (void)customCommandsProvider->load();
    auto windowsSearchProvider = std::make_shared<lcc::platform::win32::WindowsSearchProvider>();

    (void)launcherService->registerProvider(builtInCommandsProvider);
    (void)launcherService->registerProvider(customCommandsProvider);
    (void)launcherService->registerProvider(installedAppsProvider);
    (void)launcherService->registerProvider(windowsSearchProvider);
    (void)launcherService->loadFrecency();

    auto launcherViewModel = std::make_unique<lcc::app::LauncherViewModel>(
        launcherService,
        customCommandsProvider);

    // Automation Engine & Profiles ViewModel (LCC-023 / LCC-024; RS-09 public WASAPI only)
    class LauncherAppBridge final : public lcc::automation::IAutomationAppLauncher {
    public:
        explicit LauncherAppBridge(std::shared_ptr<lcc::platform::win32::InstalledAppsProvider> p)
            : provider_(std::move(p)) {}
        lcc::Result<void> launchExecutable(std::string_view exe, std::string_view args) override {
            return provider_->launchExecutable(exe, args, false);
        }
    private:
        std::shared_ptr<lcc::platform::win32::InstalledAppsProvider> provider_;
    };

    auto powerPlanWin32 = std::make_shared<lcc::platform::win32::PowerPlanWin32>();
    auto wasapiAudioWin32 = std::make_shared<lcc::platform::win32::WasapiAudioWin32>();
    auto macroSenderWin32 = std::make_shared<lcc::platform::win32::MacroSenderWin32>();
    auto powerShellRunner = std::make_shared<lcc::platform::win32::PowerShellJobRunner>();
    auto macroRecursionGuard = std::make_shared<lcc::automation::MacroRecursionGuard>();
    auto automationAppBridge = std::make_shared<LauncherAppBridge>(installedAppsProvider);

    auto automationEngine = std::make_shared<lcc::automation::AutomationEngine>();
    auto powerPlanAction = std::make_shared<lcc::automation::PowerPlanAction>(powerPlanWin32, actionCoordinator);
    auto audioVolumeAction = std::make_shared<lcc::automation::AudioVolumeAction>(wasapiAudioWin32, actionCoordinator);
    auto launchAppAction = std::make_shared<lcc::automation::LaunchAppAction>(automationAppBridge, actionCoordinator);
    auto closeAppAction = std::make_shared<lcc::automation::CloseAppAction>(
        processAdapter,
        lcc::processes::ProtectedProcessGuard(selfPid),
        actionCoordinator);
    auto toastAction = std::make_shared<lcc::automation::ToastAction>();
    auto macroAction = std::make_shared<lcc::automation::MacroAction>(
        macroSenderWin32, macroRecursionGuard, /*optInEnabled=*/false, actionCoordinator);
    auto powerShellAction = std::make_shared<lcc::automation::PowerShellAction>(
        powerShellRunner, actionCoordinator);

    (void)automationEngine->registerAction(powerPlanAction);
    (void)automationEngine->registerAction(audioVolumeAction);
    (void)automationEngine->registerAction(launchAppAction);
    (void)automationEngine->registerAction(closeAppAction);
    (void)automationEngine->registerAction(toastAction);
    (void)automationEngine->registerAction(macroAction);
    (void)automationEngine->registerAction(powerShellAction);

    (void)rollbackEngine->registerHandler(
        std::make_shared<lcc::automation::PowerPlanRollbackHandler>(powerPlanWin32));
    (void)rollbackEngine->registerHandler(
        std::make_shared<lcc::automation::AudioVolumeRollbackHandler>(wasapiAudioWin32));

    const auto automationProfilesPath =
        controller.configManager()->configPath().parent_path() / "profiles" / "automation.json";
    auto automationViewModel = std::make_unique<lcc::app::AutomationViewModel>(
        automationEngine,
        automationProfilesPath,
        powerShellAction,
        macroAction,
        macroRecursionGuard,
        processAdapter,
        powerPlanWin32,
        telemetryHub,
        []() { return std::make_shared<lcc::platform::win32::HotkeyWin32>(); });
    (void)automationViewModel->loadProfiles();

    // Gaming Module: Detector, 6-Scenario Lifecycle, Session Analytics, Optional PresentMon & HUD (LCC-025..027)
    const auto gamingDbPath = controller.database()->databasePath();
    auto preGameSnapshotStore = std::make_shared<lcc::gaming::SqlitePreGameSnapshotStore>(gamingDbPath);
    (void)preGameSnapshotStore->open();
    auto gameSessionRepository = std::make_shared<lcc::gaming::SqliteGameSessionRepository>(gamingDbPath);
    (void)gameSessionRepository->open();
    auto presentMonWin32Adapter = std::make_shared<lcc::platform::win32::PresentMonWin32Adapter>();
    auto presentMonProvider = std::make_shared<lcc::gaming::PresentMonProvider>(presentMonWin32Adapter);
    auto gameSessionAnalytics = std::make_shared<lcc::gaming::GameSessionAnalytics>(
        gameSessionRepository,
        presentMonProvider);

    lcc::gaming::GameDetectorConfig gameDetectorCfg;
    auto gameDetector = std::make_shared<lcc::gaming::GameDetector>(
        processAdapter,
        gameDetectorCfg,
        &lcc::platform::win32::HudOverlayWindow::queryForegroundWindowPid);

    auto hudOverlayWindow = std::make_shared<lcc::platform::win32::HudOverlayWindow>();

    lcc::app::GamingViewModel* gamingViewModelRaw = nullptr;
    lcc::gaming::GameProfileLifecycleDependencies gamingDeps;
    gamingDeps.snapshotStore = preGameSnapshotStore;
    gamingDeps.powerPlanAdapter = powerPlanWin32;
    gamingDeps.audioAdapter = wasapiAudioWin32; // RS-09 VERIFIED DECIDED: public WASAPI volume/mute only
    gamingDeps.processAdapter = processAdapter;
    gamingDeps.processGuard = lcc::processes::ProtectedProcessGuard(selfPid);
    gamingDeps.auditRepository = auditRepoAlias;
    gamingDeps.sessionAnalytics = gameSessionAnalytics;
    gamingDeps.telemetryHub = telemetryHub;
    gamingDeps.bootTimeUtcMsProvider = &lcc::platform::win32::HudOverlayWindow::queryWindowsBootTimeUtcMs;
    gamingDeps.onHudStateChanged = [&gamingViewModelRaw](bool enabled, const lcc::HudConfig& cfg) {
        if (gamingViewModelRaw != nullptr) {
            gamingViewModelRaw->handleHudStateFromLifecycle(enabled, cfg);
        }
    };
    auto gameProfileLifecycle = std::make_shared<lcc::gaming::GameProfileLifecycle>(std::move(gamingDeps));
    (void)gameProfileLifecycle->recoverOnStartup();

    const auto gamingProfilesPath =
        controller.configManager()->configPath().parent_path() / "profiles" / "gaming.json";
    auto gamingViewModel = std::make_unique<lcc::app::GamingViewModel>(
        gameDetector,
        gameProfileLifecycle,
        gameSessionAnalytics,
        hudOverlayWindow,
        gamingProfilesPath,
        powerPlanWin32,
        wasapiAudioWin32,
        telemetryHub);
    gamingViewModelRaw = gamingViewModel.get();
    (void)gamingViewModel->loadState();

    if (!smokeExit) {
        startupViewModel->refresh();
        storageAnalyzerViewModel->refreshVolumes();
        optimizerViewModel->refreshSettings();
        (void)launcherViewModel->bindGlobalHotkey(
            QString::fromUtf8(controller.configManager()->config().launcherHotkey));
        launcherViewModel->refreshIndex();
        gamingViewModel->refreshLibrary();
    }

    const auto teardownAppViewModels = [&]() {
        confirmDialogBridge.cancelActive();
        gamingViewModelRaw = nullptr;
        if (gamingViewModel) {
            gamingViewModel->shutdown();
            gamingViewModel.reset();
        }
        if (gameProfileLifecycle) {
            (void)gameProfileLifecycle->shutdown();
            gameProfileLifecycle.reset();
        }
        if (gameDetector) {
            gameDetector->stopWatching();
            gameDetector.reset();
        }
        if (hudOverlayWindow) {
            hudOverlayWindow->hide();
            hudOverlayWindow.reset();
        }
        gameSessionAnalytics.reset();
        if (presentMonProvider) {
            presentMonProvider->shutdown();
            presentMonProvider.reset();
        }
        presentMonWin32Adapter.reset();
        if (gameSessionRepository) {
            gameSessionRepository->close();
            gameSessionRepository.reset();
        }
        if (preGameSnapshotStore) {
            preGameSnapshotStore->close();
            preGameSnapshotStore.reset();
        }
        if (automationViewModel) {
            automationViewModel->shutdown();
            automationViewModel.reset();
        }
        if (automationEngine) {
            automationEngine->stop();
            automationEngine.reset();
        }
        powerShellAction.reset();
        macroAction.reset();
        toastAction.reset();
        closeAppAction.reset();
        launchAppAction.reset();
        audioVolumeAction.reset();
        powerPlanAction.reset();
        automationAppBridge.reset();
        macroRecursionGuard.reset();
        powerShellRunner.reset();
        macroSenderWin32.reset();
        if (wasapiAudioWin32) {
            wasapiAudioWin32->shutdown();
            wasapiAudioWin32.reset();
        }
        powerPlanWin32.reset();
        if (launcherViewModel) {
            launcherViewModel->shutdown();
            launcherViewModel.reset();
        }
        if (launcherService) {
            launcherService->shutdown();
            launcherService.reset();
        }
        if (hotkeyWin32) {
            hotkeyWin32->shutdown();
            hotkeyWin32.reset();
        }
        if (frecencyStore) {
            frecencyStore->close();
            frecencyStore.reset();
        }
        windowsSearchProvider.reset();
        customCommandsProvider.reset();
        installedAppsProvider.reset();
        builtInCommandsProvider.reset();
        shellIconCache.reset();
        if (optimizerViewModel) {
            optimizerViewModel->shutdown();
            optimizerViewModel.reset();
        }
        bloatwareDetector.reset();
        appxAdapter.reset();
        settingsEngine.reset();
        settingsAdapter.reset();
        if (storageAnalyzerViewModel) {
            storageAnalyzerViewModel->shutdown();
            storageAnalyzerViewModel.reset();
        }
        storageAnalyzerService.reset();
        storageScannerAdapter.reset();
        if (cleanerViewModel) {
            cleanerViewModel->shutdown();
            cleanerViewModel.reset();
        }
        cleanerService.reset();
        cleanerAdapter.reset();
        if (startupViewModel) {
            startupViewModel->shutdown();
            startupViewModel.reset();
        }
        startupService.reset();
        startupAdapter.reset();
        actionCoordinator.reset();
        if (processViewModel) {
            processViewModel->shutdown();
            processViewModel.reset();
        }
        processService.reset();
        processAdapter.reset();
        if (trustVerifierCache) {
            trustVerifierCache->stop();
            trustVerifierCache.reset();
        }
        if (hardwareViewModel) {
            hardwareViewModel->shutdown();
            hardwareViewModel.reset();
        }
        hardwareService.reset();
        storageProvider.reset();
        if (dashboardViewModel) {
            dashboardViewModel->shutdown();
            dashboardViewModel.reset();
        }
        if (telemetryHub) {
            telemetryHub->stop();
            telemetryHub.reset();
        }
        if (nvmlProvider) {
            nvmlProvider->shutdown();
            nvmlProvider.reset();
        }
        winApiProvider.reset();
        auditViewModel.reset();
        rollbackEngine.reset();
    };

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());
    engine.addImageProvider(QStringLiteral("launcher-icons"), new lcc::app::LauncherIconProvider(shellIconCache));
    engine.rootContext()->setContextProperty(QStringLiteral("appController"), &controller);
    engine.rootContext()->setContextProperty(QStringLiteral("dwmTitlebar"), controller.dwmTitlebar());
    engine.rootContext()->setContextProperty(QStringLiteral("navigationController"), &navigationController);
    engine.rootContext()->setContextProperty(QStringLiteral("confirmDialogBridge"), &confirmDialogBridge);
    engine.rootContext()->setContextProperty(QStringLiteral("auditViewModel"), auditViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("dashboardViewModel"), dashboardViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("hardwareViewModel"), hardwareViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("processViewModel"), processViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("startupViewModel"), startupViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("cleanerViewModel"), cleanerViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("storageAnalyzerViewModel"), storageAnalyzerViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("optimizerViewModel"), optimizerViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("launcherViewModel"), launcherViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("automationViewModel"), automationViewModel.get());
    engine.rootContext()->setContextProperty(QStringLiteral("gamingViewModel"), gamingViewModel.get());

    QQuickWindow* mainWindow = nullptr;
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(1); },
        Qt::QueuedConnection);

    engine.loadFromModule(QStringLiteral("LegionControlCenter.Shell"), QStringLiteral("MainWindow"));
    if (engine.rootObjects().isEmpty()) {
        if (auto log = lcc::Logger::get()) {
            log->critical("Failed to load QML module LegionControlCenter.Shell/MainWindow");
        }
        teardownAppViewModels();
        controller.shutdown();
        lcc::Logger::shutdown();
        return 1;
    }

    mainWindow = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (!mainWindow) {
        if (auto log = lcc::Logger::get()) {
            log->critical("Root QML object is not a QQuickWindow");
        }
        teardownAppViewModels();
        controller.shutdown();
        lcc::Logger::shutdown();
        return 1;
    }

    controller.attachWindow(mainWindow, &singleInstance, !smokeExit);

    bool firstFrameLogged = false;
    QObject::connect(mainWindow, &QQuickWindow::frameSwapped, mainWindow, [&]() {
        if (firstFrameLogged) {
            return;
        }
        firstFrameLogged = true;
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startupBegin).count();
        const auto api = mainWindow->rendererInterface()
            ? mainWindow->rendererInterface()->graphicsApi()
            : QSGRendererInterface::Unknown;

        if (auto log = lcc::Logger::get()) {
            log->info(
                "First frame rendered in {} ms (rhi_api={}, dpr={:.2f}, size={}x{})",
                elapsedMs,
                static_cast<int>(api),
                mainWindow->devicePixelRatio(),
                mainWindow->width(),
                mainWindow->height());
        }

        if (smokeExit) {
            QTimer::singleShot(0, &app, [&]() { controller.requestExit(); });
        }
    });

    QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, [&]() {
        teardownAppViewModels();
        controller.shutdown();
    });

    const bool startHidden = !smokeExit && (cliMinimized || controller.configManager()->config().startMinimized);
    if (!startHidden) {
        mainWindow->show();
    }

    const int exitCode = app.exec();
    teardownAppViewModels();
    controller.shutdown();
    lcc::Logger::shutdown();
    return exitCode;
}
