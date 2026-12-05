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
        p1.creationTimeFileTime = 0ULL;
        p1.name = "csrss.exe";
        p1.executablePath = "C:\\Windows\\System32\\csrss.exe";
        p1.publisher = "";
        p1.cpuPercent = 0.8;
        p1.privateWorkingSetBytes = 12ULL * 1024 * 1024;
        p1.priority = lcc::ProcessPriority::High;
        p1.signature = lcc::SignatureStatus::Unknown;
        p1.elevated = true;
        p1.isProtectedCritical = true;
        out.push_back(std::move(p1));

        // Real 57-bit Windows 11 FILETIME values (> Number.MAX_SAFE_INTEGER = 2^53 - 1)
        // to regress JS double precision loss on Trusted / Unsigned / Untrusted selection.
        lcc::ProcessInfo p2;
        p2.pid = 4200;
        p2.creationTimeFileTime = 134150987654321987ULL;
        p2.name = "game_launcher.exe";
        p2.executablePath = "C:\\Games\\game_launcher.exe";
        p2.publisher = "";
        p2.cpuPercent = 28.4;
        p2.privateWorkingSetBytes = 256ULL * 1024 * 1024;
        p2.priority = lcc::ProcessPriority::Normal;
        p2.signature = lcc::SignatureStatus::Unsigned;
        p2.elevated = false;
        p2.isProtectedCritical = false;
        p2.ownedByCurrentUser = true;
        out.push_back(std::move(p2));

        lcc::ProcessInfo p3;
        p3.pid = 5100;
        p3.creationTimeFileTime = 134150123456789123ULL;
        p3.name = "legion_app.exe";
        p3.executablePath = "C:\\Program Files\\Legion\\legion_app.exe";
        p3.publisher = "Lenovo";
        p3.cpuPercent = 18.2;
        p3.privateWorkingSetBytes = 128ULL * 1024 * 1024;
        p3.priority = lcc::ProcessPriority::Normal;
        p3.signature = lcc::SignatureStatus::ValidTrusted;
        p3.elevated = true;
        p3.isProtectedCritical = false;
        p3.ownedByCurrentUser = true;
        out.push_back(std::move(p3));

        lcc::ProcessInfo p4;
        p4.pid = 6200;
        p4.creationTimeFileTime = 134150555555555557ULL;
        p4.name = "untrusted_tool.exe";
        p4.executablePath = "C:\\Tools\\untrusted_tool.exe";
        p4.publisher = "Unknown";
        p4.cpuPercent = 9.1;
        p4.privateWorkingSetBytes = 64ULL * 1024 * 1024;
        p4.priority = lcc::ProcessPriority::Normal;
        p4.signature = lcc::SignatureStatus::InvalidOrUntrusted;
        p4.elevated = false;
        p4.isProtectedCritical = false;
        p4.ownedByCurrentUser = true;
        out.push_back(std::move(p4));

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
