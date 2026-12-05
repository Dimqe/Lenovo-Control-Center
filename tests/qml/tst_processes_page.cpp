#include "ConfirmDialogBridge.hpp"
#include "LccSvgIconProvider.hpp"
#include "ProcessSnapshotService.hpp"
#include "ProcessViewModel.hpp"

#include "lcc/contracts/IProcessAdapter.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

#include <memory>
#include <vector>

static void initProcessesTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

class MockQuickProcessAdapter final : public lcc::IProcessAdapter {
public:
    lcc::Result<std::vector<lcc::ProcessInfo>> enumerateProcesses() override {
        std::vector<lcc::ProcessInfo> out;

        lcc::ProcessInfo p1;
        p1.pid = 4;
        p1.creationTimeFileTime = 100;
        p1.name = "csrss.exe";
        p1.executablePath = "C:\\Windows\\System32\\csrss.exe";
        p1.publisher = "Microsoft Windows";
        p1.cpuPercent = 0.8;
        p1.privateWorkingSetBytes = 12ULL * 1024 * 1024;
        p1.priority = lcc::ProcessPriority::High;
        p1.signature = lcc::SignatureStatus::ValidTrusted;
        p1.elevated = true;
        p1.isProtectedCritical = true;
        out.push_back(std::move(p1));

        lcc::ProcessInfo p2;
        p2.pid = 4200;
        p2.creationTimeFileTime = 42000;
        p2.name = "game_launcher.exe";
        p2.executablePath = "C:\\Games\\game_launcher.exe";
        p2.publisher = "";
        p2.cpuPercent = 18.4;
        p2.privateWorkingSetBytes = 256ULL * 1024 * 1024;
        p2.priority = lcc::ProcessPriority::Normal;
        p2.signature = lcc::SignatureStatus::Unsigned;
        p2.elevated = false;
        p2.isProtectedCritical = false;
        p2.ownedByCurrentUser = true;
        out.push_back(std::move(p2));

        return lcc::Result<std::vector<lcc::ProcessInfo>>::ok(std::move(out));
    }

    lcc::Result<void> terminateProcess(uint32_t, uint64_t, bool) override {
        return lcc::Result<void>::ok();
    }

    lcc::Result<void> setPriorityClass(uint32_t, uint64_t, lcc::ProcessPriority) override {
        return lcc::Result<void>::ok();
    }
};

class ProcessesPageTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit ProcessesPageTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

public slots:
    void applicationAvailable() {
        initProcessesTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        auto adapter = std::make_shared<MockQuickProcessAdapter>();
        auto service = std::make_shared<lcc::processes::ProcessSnapshotService>(
            std::move(adapter),
            lcc::processes::ProtectedProcessGuard(0));
        vm_ = std::make_unique<lcc::app::ProcessViewModel>(std::move(service), &dialog_);
        vm_->refreshSync();

        engine->rootContext()->setContextProperty(QStringLiteral("testProcessVm"), vm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testConfirmDialog"), &dialog_);
    }

private:
    lcc::app::ConfirmDialogBridge dialog_;
    std::unique_ptr<lcc::app::ProcessViewModel> vm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_processes_page, ProcessesPageTestSetup)

#include "tst_processes_page.moc"
