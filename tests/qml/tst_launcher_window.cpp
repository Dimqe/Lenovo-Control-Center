#include "BuiltInCommandsProvider.hpp"
#include "CustomCommandsProvider.hpp"
#include "HotkeyManager.hpp"
#include "LauncherIconProvider.hpp"
#include "LauncherService.hpp"
#include "LauncherViewModel.hpp"
#include "LccSvgIconProvider.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QTest>
#include <QWindow>
#include <QtQuickTest/quicktest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static void initLauncherTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

using namespace lcc;
using namespace lcc::launcher;

class MockHotkeyBackend final : public IHotkeyBackend {
public:
    Result<void> registerGlobalHotkey(
        const HotkeyChord& chord,
        HotkeyTriggeredCallback onTriggered) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (conflictEnabled_ && formatHotkeyChord(chord) == conflictSpec_) {
            return Result<void>::err(Error{
                .code = ErrorCode::AlreadyRunning,
                .message = "Hotkey is already registered by another application.",
                .win32Error = 1409,
                .context = "MockHotkeyBackend::registerGlobalHotkey",
            });
        }
        registered_ = true;
        activeChord_ = chord;
        callback_ = std::move(onTriggered);
        return Result<void>::ok();
    }

    void unregisterGlobalHotkey() override {
        std::lock_guard<std::mutex> lock(mutex_);
        registered_ = false;
        callback_ = nullptr;
    }

    bool isRegistered() const noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        return registered_;
    }

    void setConflict(bool enabled, std::string spec = "Alt+Space") {
        std::lock_guard<std::mutex> lock(mutex_);
        conflictEnabled_ = enabled;
        conflictSpec_ = std::move(spec);
    }

    void triggerFromWorkerThread() {
        HotkeyTriggeredCallback cb;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cb = callback_;
        }
        if (cb) {
            std::thread([cb = std::move(cb)]() { cb(); }).join();
        }
    }

private:
    mutable std::mutex mutex_;
    bool registered_{false};
    HotkeyChord activeChord_{};
    HotkeyTriggeredCallback callback_;
    bool conflictEnabled_{false};
    std::string conflictSpec_{"Alt+Space"};
};

class TestLauncherProbe final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString lastBuiltInCommand READ lastBuiltInCommand NOTIFY stateChanged)
    Q_PROPERTY(QString lastExecutedAppId READ lastExecutedAppId NOTIFY stateChanged)
    Q_PROPERTY(bool lastExecutedElevated READ lastExecutedElevated NOTIFY stateChanged)
    Q_PROPERTY(int executeCount READ executeCount NOTIFY stateChanged)

public:
    explicit TestLauncherProbe(std::shared_ptr<MockHotkeyBackend> hotkeyBackend, QObject* parent = nullptr)
        : QObject(parent)
        , hotkeyBackend_(std::move(hotkeyBackend)) {}

    QString lastBuiltInCommand() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastBuiltInCommand_;
    }

    QString lastExecutedAppId() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastExecutedAppId_;
    }

    bool lastExecutedElevated() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastExecutedElevated_;
    }

    int executeCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return executeCount_;
    }

    void recordBuiltIn(std::string_view cmdId) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastBuiltInCommand_ = QString::fromUtf8(cmdId.data(), static_cast<qsizetype>(cmdId.size()));
            ++executeCount_;
        }
        emit stateChanged();
    }

    void recordAppExecution(std::string_view itemId, bool elevated) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastExecutedAppId_ = QString::fromUtf8(itemId.data(), static_cast<qsizetype>(itemId.size()));
            lastExecutedElevated_ = elevated;
            ++executeCount_;
        }
        emit stateChanged();
    }

    Q_INVOKABLE void reset() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastBuiltInCommand_.clear();
            lastExecutedAppId_.clear();
            lastExecutedElevated_ = false;
            executeCount_ = 0;
        }
        emit stateChanged();
    }

    Q_INVOKABLE void setHotkeyConflict(bool enabled) {
        if (hotkeyBackend_) {
            hotkeyBackend_->setConflict(enabled, "Alt+Space");
        }
    }

    Q_INVOKABLE void simulateGlobalHotkey() {
        if (hotkeyBackend_) {
            hotkeyBackend_->triggerFromWorkerThread();
        }
    }

    Q_INVOKABLE void sendKeyToWindow(QWindow* targetWindow, int key, int modifiers = 0) {
        if (targetWindow != nullptr) {
            QTest::keyClick(
                targetWindow,
                static_cast<Qt::Key>(key),
                static_cast<Qt::KeyboardModifiers>(modifiers));
        }
    }

signals:
    void stateChanged();

private:
    std::shared_ptr<MockHotkeyBackend> hotkeyBackend_;
    mutable std::mutex mutex_;
    QString lastBuiltInCommand_;
    QString lastExecutedAppId_;
    bool lastExecutedElevated_{false};
    int executeCount_{0};
};

class MockAppsProvider final
    : public ILauncherProvider
    , public ICustomCommandExecutor {
public:
    explicit MockAppsProvider(TestLauncherProbe* probe)
        : probe_(probe) {}

    std::string providerId() const override { return "mock.apps"; }

    Result<std::vector<LauncherItem>> collectItems(std::stop_token) override {
        std::vector<LauncherItem> out;
        out.push_back(LauncherItem{
            .id = "app:wt",
            .kind = LauncherItemKind::Application,
            .title = "Windows Terminal",
            .subtitle = "C:\\Program Files\\WindowsApps\\wt.exe",
            .executableOrUri = "C:\\Program Files\\WindowsApps\\wt.exe",
            .iconCacheKey = "",
            .supportsElevation = true,
        });
        out.push_back(LauncherItem{
            .id = "app:vscode",
            .kind = LauncherItemKind::Application,
            .title = "Visual Studio Code",
            .subtitle = "C:\\Users\\Demo\\AppData\\Local\\Programs\\VSCode\\Code.exe",
            .executableOrUri = "C:\\Users\\Demo\\AppData\\Local\\Programs\\VSCode\\Code.exe",
            .iconCacheKey = "",
            .supportsElevation = true,
        });
        out.push_back(LauncherItem{
            .id = "file:report",
            .kind = LauncherItemKind::File,
            .title = "Quarterly Report.pdf",
            .subtitle = "C:\\Users\\Demo\\Documents\\Quarterly Report.pdf",
            .executableOrUri = "C:\\Users\\Demo\\Documents\\Quarterly Report.pdf",
            .iconCacheKey = "",
            .supportsElevation = false,
        });
        return Result<std::vector<LauncherItem>>::ok(std::move(out));
    }

    Result<void> executeItem(const LauncherItem& item, bool runElevated) override {
        if (probe_) {
            probe_->recordAppExecution(item.id, runElevated);
        }
        return Result<void>::ok();
    }

    Result<void> launchExecutable(
        std::string_view executablePath,
        std::string_view,
        bool runElevated) override {
        if (probe_) {
            probe_->recordAppExecution(executablePath, runElevated);
        }
        return Result<void>::ok();
    }

private:
    TestLauncherProbe* probe_{nullptr};
};

class LauncherWindowTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit LauncherWindowTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("lcc_tst_launcher_window_" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(tempDir_, ec);
    }

    ~LauncherWindowTestSetup() override {
        if (launcherVm_) {
            launcherVm_->shutdown();
            launcherVm_.reset();
        }
        if (launcherService_) {
            launcherService_->shutdown();
            launcherService_.reset();
        }
        std::error_code ec;
        if (!tempDir_.empty()) {
            std::filesystem::remove_all(tempDir_, ec);
        }
    }

public slots:
    void applicationAvailable() {
        initLauncherTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());
        engine->addImageProvider(QStringLiteral("launcher-icons"), new lcc::app::LauncherIconProvider(nullptr));

        hotkeyBackend_ = std::make_shared<MockHotkeyBackend>();
        probe_ = std::make_unique<TestLauncherProbe>(hotkeyBackend_);

        launcherService_ = std::make_shared<LauncherService>(nullptr, hotkeyBackend_, nullptr);

        auto builtIn = std::make_shared<BuiltInCommandsProvider>();
        builtIn->setDefaultHandler([probe = probe_.get()](std::string_view cmdId) -> Result<void> {
            probe->recordBuiltIn(cmdId);
            return Result<void>::ok();
        });

        auto mockApps = std::make_shared<MockAppsProvider>(probe_.get());
        customProvider_ = std::make_shared<CustomCommandsProvider>(
            tempDir_ / "custom_commands.json",
            mockApps);

        (void)launcherService_->registerProvider(builtIn);
        (void)launcherService_->registerProvider(mockApps);
        (void)launcherService_->registerProvider(customProvider_);
        (void)launcherService_->refreshSync();

        launcherVm_ = std::make_unique<lcc::app::LauncherViewModel>(launcherService_, customProvider_);
        (void)launcherVm_->bindGlobalHotkey(QStringLiteral("Ctrl+Shift+Space"));

        engine->rootContext()->setContextProperty(QStringLiteral("testLauncherVm"), launcherVm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testProbe"), probe_.get());
    }

private:
    std::filesystem::path tempDir_;
    std::shared_ptr<MockHotkeyBackend> hotkeyBackend_;
    std::unique_ptr<TestLauncherProbe> probe_;
    std::shared_ptr<LauncherService> launcherService_;
    std::shared_ptr<CustomCommandsProvider> customProvider_;
    std::unique_ptr<lcc::app::LauncherViewModel> launcherVm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_launcher_window, LauncherWindowTestSetup)

#include "tst_launcher_window.moc"
