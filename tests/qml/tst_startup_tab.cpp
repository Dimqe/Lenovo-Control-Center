#include "ConfirmDialogBridge.hpp"
#include "LccSvgIconProvider.hpp"
#include "StartupService.hpp"
#include "StartupViewModel.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

#include <map>
#include <memory>
#include <vector>

static void initStartupTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

using namespace lcc::optimizer;

class MockQuickStartupAdapter final : public IStartupAdapter {
public:
    std::map<std::string, StartupEntry> store;

    MockQuickStartupAdapter() {
        StartupEntry e1;
        e1.location = StartupLocation::HkcuRun;
        e1.entryName = "Discord";
        e1.command = "\"C:\\Users\\Demo\\AppData\\Local\\Discord\\Update.exe\"";
        e1.enabled = true;
        e1.approvalFormat = StartupApprovalFormat::Absent;
        StartupService::applyPolicy(e1);
        store[e1.id] = e1;

        StartupEntry e2;
        e2.location = StartupLocation::HkcuRun;
        e2.entryName = "CorruptEntry";
        e2.command = "C:\\Tools\\corrupt.exe";
        e2.approvalFormat = StartupApprovalFormat::Unsupported;
        StartupService::applyPolicy(e2);
        store[e2.id] = e2;
    }

    lcc::Result<std::vector<StartupEntry>> enumerateEntries() override {
        std::vector<StartupEntry> out;
        for (const auto& [_, e] : store) {
            out.push_back(e);
        }
        return lcc::Result<std::vector<StartupEntry>>::ok(std::move(out));
    }

    lcc::Result<StartupEntry> readEntry(StartupLocation loc, std::string_view name) override {
        const auto id = makeStartupEntryId(loc, name);
        auto it = store.find(id);
        if (it == store.end()) {
            return lcc::Result<StartupEntry>::err(
                lcc::Error{lcc::ErrorCode::NotFound, "Not found", 0, "mock"});
        }
        return lcc::Result<StartupEntry>::ok(it->second);
    }

    lcc::Result<void> writeStartupApproved(
        StartupLocation loc,
        std::string_view name,
        const std::array<uint8_t, 12>& bytes) override {
        const auto id = makeStartupEntryId(loc, name);
        auto it = store.find(id);
        if (it == store.end()) {
            return lcc::Result<void>::err(
                lcc::Error{lcc::ErrorCode::NotFound, "Not found", 0, "mock"});
        }
        const auto parsed = parseStartupApprovedBytes(bytes);
        it->second.approvalFormat = parsed.format;
        it->second.enabled = parsed.enabled;
        it->second.rawApprovalBytes = bytes;
        return lcc::Result<void>::ok();
    }

    lcc::Result<void> deleteStartupApproved(StartupLocation, std::string_view) override {
        return lcc::Result<void>::ok();
    }

    lcc::Result<void> setScheduledTaskEnabled(std::string_view, bool) override {
        return lcc::Result<void>::ok();
    }

    uint64_t currentUtcFileTime() const noexcept override { return 0x01DB45C112358C2BULL; }
};

class StartupTabTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit StartupTabTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

public slots:
    void applicationAvailable() {
        initStartupTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        auto adapter = std::make_shared<MockQuickStartupAdapter>();
        auto service = std::make_shared<StartupService>(std::move(adapter));
        vm_ = std::make_unique<lcc::app::StartupViewModel>(std::move(service), &dialog_);
        vm_->refreshSync();

        engine->rootContext()->setContextProperty(QStringLiteral("testStartupVm"), vm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testConfirmDialog"), &dialog_);
    }

private:
    lcc::app::ConfirmDialogBridge dialog_;
    std::unique_ptr<lcc::app::StartupViewModel> vm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_startup_tab, StartupTabTestSetup)

#include "tst_startup_tab.moc"
