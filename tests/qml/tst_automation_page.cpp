#include "AutomationActions.hpp"
#include "AutomationEngine.hpp"
#include "AutomationInterfaces.hpp"
#include "AutomationTriggers.hpp"
#include "AutomationViewModel.hpp"
#include "LccSvgIconProvider.hpp"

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
#include <thread>

static void initAutomationTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

using namespace lcc;
using namespace lcc::automation;

class TestAutomationProbe final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int scriptRuns READ scriptRuns NOTIFY stateChanged)
    Q_PROPERTY(bool lastScriptCancelled READ lastScriptCancelled NOTIFY stateChanged)
    Q_PROPERTY(double lastAudioVolume READ lastAudioVolume NOTIFY stateChanged)

public:
    explicit TestAutomationProbe(QObject* parent = nullptr) : QObject(parent) {}

    int scriptRuns() const { return scriptRuns_.load(std::memory_order_acquire); }
    bool lastScriptCancelled() const { return lastScriptCancelled_.load(std::memory_order_acquire); }
    double lastAudioVolume() const { return lastAudioVolume_.load(std::memory_order_acquire); }

    void recordScriptRun(bool cancelled) {
        scriptRuns_.fetch_add(1, std::memory_order_acq_rel);
        lastScriptCancelled_.store(cancelled, std::memory_order_release);
        emit stateChanged();
    }

    void recordAudioVolume(double v) {
        lastAudioVolume_.store(v, std::memory_order_release);
        emit stateChanged();
    }

    Q_INVOKABLE void reset() {
        scriptRuns_.store(0, std::memory_order_release);
        lastScriptCancelled_.store(false, std::memory_order_release);
        lastAudioVolume_.store(-1.0, std::memory_order_release);
        emit stateChanged();
    }

signals:
    void stateChanged();

private:
    std::atomic<int> scriptRuns_{0};
    std::atomic<bool> lastScriptCancelled_{false};
    std::atomic<double> lastAudioVolume_{-1.0};
};

class MockAudioAdapter final : public IAudioAdapter {
public:
    explicit MockAudioAdapter(TestAutomationProbe* probe) : probe_(probe) {}

    AudioEndpointState state{
        .deviceId = "{0.0.0.00000000}.{mock-dev}",
        .friendlyName = "Mock Headset",
        .volumeScalar = 0.50f,
        .muted = false,
        .isActive = true,
    };

    Result<std::vector<AudioEndpointInfo>> listActiveEndpoints(AudioDataFlow flow) const override {
        return Result<std::vector<AudioEndpointInfo>>::ok({
            AudioEndpointInfo{state.deviceId, state.friendlyName, flow, true, true, true, true},
        });
    }

    Result<AudioEndpointState> readEndpointState(std::string_view, AudioDataFlow, AudioEndpointRole) const override {
        return Result<AudioEndpointState>::ok(state);
    }

    Result<AudioEndpointState> applyEndpointState(
        std::string_view,
        AudioDataFlow,
        AudioEndpointRole,
        std::optional<float> targetVolumeScalar,
        std::optional<bool> targetMuted) override {
        if (targetVolumeScalar) state.volumeScalar = *targetVolumeScalar;
        if (targetMuted) state.muted = *targetMuted;
        if (probe_) probe_->recordAudioVolume(state.volumeScalar);
        return Result<AudioEndpointState>::ok(state);
    }

    Result<uint64_t> subscribeDeviceNotifications(AudioDeviceNotificationCallback) override {
        return Result<uint64_t>::ok(1u);
    }
    void unsubscribeDeviceNotifications(uint64_t) override {}

private:
    TestAutomationProbe* probe_{nullptr};
};

class MockScriptRunner final : public IScriptJobRunner {
public:
    explicit MockScriptRunner(TestAutomationProbe* probe) : probe_(probe) {}

    Result<ScriptRunResult> runScript(const ScriptRunRequest& req, std::stop_token stopToken) override {
        ScriptRunResult out;
        if (req.scriptContent.find("LONG_SLEEP") != std::string::npos) {
            if (req.onOutput) {
                req.onOutput(ScriptOutputStream::Stdout, "LONG_SLEEP_STARTED\n");
            }
            for (int i = 0; i < 200 && !stopToken.stop_requested(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            out.cancelled = stopToken.stop_requested();
            out.exitCode = out.cancelled ? 1 : 0;
            if (probe_) probe_->recordScriptRun(out.cancelled);
            return Result<ScriptRunResult>::ok(std::move(out));
        }

        if (req.onOutput) {
            req.onOutput(ScriptOutputStream::Stdout, "MOCK_STDOUT_OK\n");
        }
        out.exitCode = 0;
        out.stdoutText = "MOCK_STDOUT_OK\n";
        if (probe_) probe_->recordScriptRun(false);
        return Result<ScriptRunResult>::ok(std::move(out));
    }

private:
    TestAutomationProbe* probe_{nullptr};
};

class AutomationPageTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit AutomationPageTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("lcc_tst_automation_page_" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(tempDir_, ec);
    }

    ~AutomationPageTestSetup() override {
        if (vm_) {
            vm_->shutdown();
            vm_.reset();
        }
        if (engine_) {
            engine_->stop();
            engine_.reset();
        }
        std::error_code ec;
        if (!tempDir_.empty()) {
            std::filesystem::remove_all(tempDir_, ec);
        }
    }

public slots:
    void applicationAvailable() {
        initAutomationTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        probe_ = std::make_unique<TestAutomationProbe>();
        engine_ = std::make_shared<AutomationEngine>();
        auto audioAdapter = std::make_shared<MockAudioAdapter>(probe_.get());
        auto scriptRunner = std::make_shared<MockScriptRunner>(probe_.get());
        auto recursionGuard = std::make_shared<MacroRecursionGuard>();

        auto audioAction = std::make_shared<AudioVolumeAction>(audioAdapter);
        auto toastAction = std::make_shared<ToastAction>();
        auto macroAction = std::make_shared<MacroAction>(nullptr, recursionGuard, false);
        auto psAction = std::make_shared<PowerShellAction>(scriptRunner);

        (void)engine_->registerAction(audioAction);
        (void)engine_->registerAction(toastAction);
        (void)engine_->registerAction(macroAction);
        (void)engine_->registerAction(psAction);

        vm_ = std::make_unique<lcc::app::AutomationViewModel>(
            engine_,
            tempDir_ / "automation.json",
            psAction,
            macroAction,
            recursionGuard);
        (void)vm_->loadProfiles();

        engine->rootContext()->setContextProperty(QStringLiteral("testAutomationVm"), vm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testProbe"), probe_.get());
    }

private:
    std::filesystem::path tempDir_;
    std::unique_ptr<TestAutomationProbe> probe_;
    std::shared_ptr<AutomationEngine> engine_;
    std::unique_ptr<lcc::app::AutomationViewModel> vm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_automation_page, AutomationPageTestSetup)

#include "tst_automation_page.moc"
