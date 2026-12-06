#include "GameDetector.hpp"
#include "GameProfileLifecycle.hpp"
#include "GamingViewModel.hpp"
#include "LccSvgIconProvider.hpp"
#include "PresentMonProvider.hpp"
#include "PresentMonWin32Adapter.hpp"
#include "SessionStatsService.hpp"
#include "lcc/contracts/IGameOverlayHost.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/services/Database.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

static void initGamingTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

using namespace lcc;
using namespace lcc::gaming;
using namespace lcc::automation;

constexpr const char* kPlanBalanced = "{381b4222-f694-41f0-9685-ff5bb260df2e}";
constexpr const char* kPlanHighPerf = "{8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c}";

class GamingTestProbe final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString activePowerPlan READ activePowerPlan NOTIFY changed)
    Q_PROPERTY(double audioVolume READ audioVolume NOTIFY changed)
    Q_PROPERTY(bool audioMuted READ audioMuted NOTIFY changed)
    Q_PROPERTY(bool hudVisible READ hudVisible NOTIFY changed)
    Q_PROPERTY(int hudShowCount READ hudShowCount NOTIFY changed)
    Q_PROPERTY(int hudHideCount READ hudHideCount NOTIFY changed)

public:
    explicit GamingTestProbe(QObject* parent = nullptr) : QObject(parent) {}

    QString activePowerPlan() const { return activePowerPlan_; }
    double audioVolume() const { return audioVolume_; }
    bool audioMuted() const { return audioMuted_; }
    bool hudVisible() const { return hudVisible_; }
    int hudShowCount() const { return hudShowCount_; }
    int hudHideCount() const { return hudHideCount_; }

    void setPowerPlan(const std::string& g) {
        activePowerPlan_ = QString::fromUtf8(g);
        emit changed();
    }
    void setAudio(float v, bool m) {
        audioVolume_ = v;
        audioMuted_ = m;
        emit changed();
    }
    void setHud(bool vis, bool incShow, bool incHide) {
        hudVisible_ = vis;
        if (incShow) ++hudShowCount_;
        if (incHide) ++hudHideCount_;
        emit changed();
    }

signals:
    void changed();

private:
    QString activePowerPlan_{QString::fromUtf8(kPlanBalanced)};
    double audioVolume_{0.45};
    bool audioMuted_{false};
    bool hudVisible_{false};
    int hudShowCount_{0};
    int hudHideCount_{0};
};

class MockPowerPlan final : public IPowerPlanAdapter {
public:
    explicit MockPowerPlan(GamingTestProbe* probe) : probe_(probe) {}

    Result<std::vector<PowerPlanInfo>> listPowerPlans() const override {
        return Result<std::vector<PowerPlanInfo>>::ok({
            {kPlanBalanced, "Balanced", activeGuid == kPlanBalanced},
            {kPlanHighPerf, "High Performance", activeGuid == kPlanHighPerf},
        });
    }
    Result<std::string> activePowerPlanGuid() const override {
        return Result<std::string>::ok(activeGuid);
    }
    Result<void> setActivePowerPlan(std::string_view guid) override {
        activeGuid = std::string(guid);
        if (probe_) probe_->setPowerPlan(activeGuid);
        return Result<void>::ok();
    }

    std::string activeGuid{kPlanBalanced};
    GamingTestProbe* probe_{nullptr};
};

class MockWasapiAudio final : public IAudioAdapter {
public:
    explicit MockWasapiAudio(GamingTestProbe* probe) : probe_(probe) {}

    AudioEndpointState state{
        .deviceId = "{wasapi-speakers}",
        .friendlyName = "Legion Speakers",
        .volumeScalar = 0.45f,
        .muted = false,
        .isActive = true,
    };

    Result<std::vector<AudioEndpointInfo>> listActiveEndpoints(AudioDataFlow flow) const override {
        return Result<std::vector<AudioEndpointInfo>>::ok({
            {state.deviceId, state.friendlyName, flow, true, true, true, true},
        });
    }
    Result<AudioEndpointState> readEndpointState(std::string_view, AudioDataFlow, AudioEndpointRole) const override {
        return Result<AudioEndpointState>::ok(state);
    }
    Result<AudioEndpointState> applyEndpointState(
        std::string_view,
        AudioDataFlow,
        AudioEndpointRole,
        std::optional<float> vol,
        std::optional<bool> muted) override {
        if (vol) state.volumeScalar = *vol;
        if (muted) state.muted = *muted;
        if (probe_) probe_->setAudio(state.volumeScalar, state.muted);
        return Result<AudioEndpointState>::ok(state);
    }
    Result<uint64_t> subscribeDeviceNotifications(AudioDeviceNotificationCallback) override {
        return Result<uint64_t>::ok(1u);
    }
    void unsubscribeDeviceNotifications(uint64_t) override {}

    GamingTestProbe* probe_{nullptr};
};

class MockProcessAdapter final : public IProcessAdapter {
public:
    Result<std::vector<ProcessInfo>> enumerateProcesses() override {
        return Result<std::vector<ProcessInfo>>::ok({});
    }
    Result<void> terminateProcess(uint32_t, uint64_t, bool) override { return Result<void>::ok(); }
    Result<void> setPriorityClass(uint32_t, uint64_t, ProcessPriority) override { return Result<void>::ok(); }
};

class MockOverlayHost final : public IGameOverlayHost {
public:
    explicit MockOverlayHost(GamingTestProbe* probe) : probe_(probe) {}

    Result<void> show(const HudConfig& cfg) override {
        if (!cfg.enabled) {
            hide();
            return Result<void>::ok();
        }
        visible_ = true;
        if (probe_) probe_->setHud(true, true, false);
        return Result<void>::ok();
    }
    void updateMetrics(const HudMetricsSnapshot&) override {}
    void hide() override {
        visible_ = false;
        if (probe_) probe_->setHud(false, false, true);
    }
    bool isVisible() const override { return visible_; }

private:
    bool visible_{false};
    GamingTestProbe* probe_{nullptr};
};

class GamingPageSetup final : public QObject {
    Q_OBJECT

public:
    GamingPageSetup() = default;

    ~GamingPageSetup() override {
        if (vm_) {
            vm_->shutdown();
            vm_.reset();
        }
        std::error_code ec;
        if (!tempDir_.empty()) {
            std::filesystem::remove_all(tempDir_, ec);
        }
    }

public slots:
    void applicationAvailable() {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        initGamingTestResources();
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("lcc_tst_gaming_page_" + std::to_string(stamp));
        std::filesystem::create_directories(tempDir_);

        const auto dbPath = tempDir_ / "lcc.db";
        db_ = std::make_shared<Database>(dbPath);
        (void)db_->open();

        probe_ = std::make_unique<GamingTestProbe>();
        auto power = std::make_shared<MockPowerPlan>(probe_.get());
        auto audio = std::make_shared<MockWasapiAudio>(probe_.get());
        auto procs = std::make_shared<MockProcessAdapter>();
        auto overlay = std::make_shared<MockOverlayHost>(probe_.get());

        auto snapStore = std::make_shared<SqlitePreGameSnapshotStore>(dbPath);
        (void)snapStore->open();
        auto sessRepo = std::make_shared<SqliteGameSessionRepository>(dbPath);
        (void)sessRepo->open();

        // PresentMon simulated as AccessDenied (not in Performance Log Users) -> honest Unavailable / "--"
        platform::win32::PresentMonEnvironmentHooks deniedHooks;
        deniedHooks.loadApiTable = []() {
            platform::win32::PresentMonApiTable t;
            t.pmOpenSession = [](platform::win32::PmSessionHandle*) {
                return platform::win32::PmStatus::InsufficientPrivileges;
            };
            t.pmCloseSession = [](platform::win32::PmSessionHandle) {
                return platform::win32::PmStatus::Success;
            };
            t.pmStartTrackingProcess = [](platform::win32::PmSessionHandle, uint32_t) {
                return platform::win32::PmStatus::InsufficientPrivileges;
            };
            t.pmStopTrackingProcess = [](platform::win32::PmSessionHandle, uint32_t) {
                return platform::win32::PmStatus::Success;
            };
            t.pmPollFrameMetrics = [](platform::win32::PmSessionHandle, uint32_t, platform::win32::PmFrameRecord*, uint32_t, uint32_t*) {
                return platform::win32::PmStatus::NoData;
            };
            return std::make_optional(t);
        };
        deniedHooks.checkServiceRunning = []() { return true; };
        deniedHooks.checkPerfLogUsersPrivilege = []() { return false; };

        auto pmAdapter = std::make_shared<platform::win32::PresentMonWin32Adapter>(deniedHooks);
        auto pmProvider = std::make_shared<PresentMonProvider>(pmAdapter);
        auto analytics = std::make_shared<GameSessionAnalytics>(sessRepo, pmProvider);

        // Seed 2 sessions in SQLite: 1 normal (PresentMon unavailable -> NaN), 1 interrupted
        GameEntry seededGame{"steam:1091500", "Cyberpunk 2077", GameSource::Steam,
                             R"(D:\Steam\Cyberpunk 2077)", {R"(D:\Steam\Cyberpunk 2077\Cyberpunk2077.exe)"}, ""};
        (void)analytics->beginSession(seededGame, 0u, "steam:1091500", 1'760'000'000'000LL);
        SessionTelemetrySample s1;
        s1.utcTimestampMs = 1'760'000'060'000LL;
        s1.cpuPercent = 52.0;
        s1.cpuTempC = 71.0;
        s1.gpuPercent = 96.0;
        s1.gpuTempC = 74.0;
        analytics->recordTelemetrySample(seededGame.id, s1);
        (void)analytics->endSession(seededGame.id, 1'760'000'300'000LL, false); // 300s

        (void)analytics->beginSession(seededGame, 0u, "steam:1091500", 1'760'001'000'000LL);
        SessionTelemetrySample s2;
        s2.utcTimestampMs = 1'760'001'060'000LL;
        s2.cpuPercent = 48.0;
        s2.cpuTempC = 68.0;
        s2.gpuPercent = 90.0;
        s2.gpuTempC = 70.0;
        analytics->recordTelemetrySample(seededGame.id, s2);
        (void)analytics->endSession(seededGame.id, 1'760'001'120'000LL, true); // 120s, interrupted

        GameDetectorConfig detCfg;
        detCfg.useDefaultLibraryRootsIfEmpty = false;
        detCfg.enableCuratedSignatures = false;
        auto detector = std::make_shared<GameDetector>(procs, detCfg);
        detector->setDiscoveredGames({seededGame});

        GameProfileLifecycleDependencies lcDeps;
        lcDeps.snapshotStore = snapStore;
        lcDeps.powerPlanAdapter = power;
        lcDeps.audioAdapter = audio;
        lcDeps.processAdapter = procs;
        lcDeps.sessionAnalytics = analytics;
        auto lifecycle = std::make_shared<GameProfileLifecycle>(std::move(lcDeps));

        vm_ = std::make_unique<lcc::app::GamingViewModel>(
            detector,
            lifecycle,
            analytics,
            overlay,
            tempDir_ / "profiles" / "gaming.json",
            power,
            audio,
            nullptr);
        (void)vm_->loadState();
        // Inject discovered game into VM state via addCustomGame or pre-populated refresh
        engine->rootContext()->setContextProperty(QStringLiteral("gamingViewModel"), vm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("gamingProbe"), probe_.get());
    }

private:
    std::filesystem::path tempDir_;
    std::shared_ptr<Database> db_;
    std::unique_ptr<GamingTestProbe> probe_;
    std::unique_ptr<lcc::app::GamingViewModel> vm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_gaming_page, GamingPageSetup)

#include "tst_gaming_page.moc"
