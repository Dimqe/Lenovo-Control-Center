#include "BloatwareDetector.hpp"
#include "CleanerService.hpp"
#include "CleanerViewModel.hpp"
#include "ConfirmDialogBridge.hpp"
#include "LccSvgIconProvider.hpp"
#include "OptimizerViewModel.hpp"
#include "SettingsEngine.hpp"
#include "StartupService.hpp"
#include "StartupViewModel.hpp"
#include "StorageAnalyzerService.hpp"
#include "StorageAnalyzerViewModel.hpp"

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
#include <string>
#include <vector>

static void initOptimizerTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

using namespace lcc;
using namespace lcc::optimizer;

class MockStartupAdapter final : public IStartupAdapter {
public:
    Result<std::vector<StartupEntry>> enumerateEntries() override {
        StartupEntry e;
        e.location = StartupLocation::HkcuRun;
        e.entryName = "DemoApp";
        e.command = "\"C:\\Demo\\app.exe\"";
        e.enabled = true;
        e.approvalFormat = StartupApprovalFormat::Absent;
        StartupService::applyPolicy(e);
        return Result<std::vector<StartupEntry>>::ok({e});
    }
    Result<StartupEntry> readEntry(StartupLocation, std::string_view) override {
        return Result<StartupEntry>::err(Error{ErrorCode::NotFound, "Not found", 0, "mock"});
    }
    Result<void> writeStartupApproved(StartupLocation, std::string_view, const std::array<uint8_t, 12>&) override {
        return Result<void>::ok();
    }
    Result<void> deleteStartupApproved(StartupLocation, std::string_view) override {
        return Result<void>::ok();
    }
    Result<void> setScheduledTaskEnabled(std::string_view, bool) override {
        return Result<void>::ok();
    }
    uint64_t currentUtcFileTime() const noexcept override { return 0x01DB45C112358C2BULL; }
};

class MockCleanerAdapter final : public ITempCleanerAdapter {
public:
    Result<CategoryScanResult> scanCategory(CleanerCategory cat, uint32_t, std::stop_token) override {
        CategoryScanResult res;
        res.category = cat;
        res.canonicalRoot = "C:\\Users\\Demo\\AppData\\Local\\Temp";
        if (cat == CleanerCategory::UserTemp) {
            CleanerCandidate c;
            c.category = cat;
            c.canonicalRoot = res.canonicalRoot;
            c.canonicalPath = res.canonicalRoot + "\\old_cache.tmp";
            c.fileName = "old_cache.tmp";
            c.sizeBytes = 65536;
            c.lastWriteTimeFileTime = 1;
            res.candidates.push_back(std::move(c));
        }
        return Result<CategoryScanResult>::ok(std::move(res));
    }
    Result<CleanerDeleteOutcome> deleteFileSafe(const CleanerCandidate&, bool) override {
        return Result<CleanerDeleteOutcome>::ok(CleanerDeleteOutcome::Deleted);
    }
    Result<WindowsTempPurgeResult> purgeWindowsTemp(uint32_t, bool dryRun, std::stop_token) override {
        WindowsTempPurgeResult r;
        r.dryRun = dryRun;
        return Result<WindowsTempPurgeResult>::ok(r);
    }
    bool pathExists(std::string_view) const override { return false; }
    uint64_t currentUtcFileTime() const noexcept override { return 100000000000000000ULL; }
};

class MockStorageAdapter final : public IStorageScannerAdapter {
public:
    Result<StorageScanReport> scanDirectory(
        std::string_view rootPath,
        const StorageScanOptions&,
        std::stop_token,
        const StorageProgressCallback&) override {
        StorageScanReport r;
        r.canonicalRoot = std::string(rootPath);
        r.root.name = "DemoDrive";
        r.root.fullPath = std::string(rootPath);
        r.root.kind = StorageEntryKind::Directory;
        r.root.sizeBytes = 10000;
        r.root.fileCount = 2;
        r.root.directoryCount = 1;

        StorageNode sub;
        sub.name = "Games";
        sub.fullPath = std::string(rootPath) + "\\Games";
        sub.kind = StorageEntryKind::Directory;
        sub.sizeBytes = 8000;
        sub.fileCount = 1;

        StorageNode f;
        f.name = "pak0.bin";
        f.fullPath = sub.fullPath + "\\pak0.bin";
        f.kind = StorageEntryKind::File;
        f.sizeBytes = 8000;
        f.fileCount = 1;
        sub.children.push_back(std::move(f));

        r.root.children.push_back(std::move(sub));
        r.stats.totalBytes = 10000;
        r.stats.totalFiles = 2;
        r.stats.totalDirectories = 1;
        return Result<StorageScanReport>::ok(std::move(r));
    }

    Result<std::vector<StorageVolumeInfo>> listVolumes() const override {
        return Result<std::vector<StorageVolumeInfo>>::ok({
            StorageVolumeInfo{"C:\\", "System", "NTFS", 500ULL << 30, 200ULL << 30, 300ULL << 30},
        });
    }

    Result<void> openInExplorer(std::string_view) const override { return Result<void>::ok(); }
};

class MockSettingsAdapter final : public IWindowsSettingsAdapter {
public:
    std::map<std::string, uint32_t> store;
    Result<RegistryDwordState> readDword(SettingScope scope, std::string_view subKey, std::string_view val) const override {
        const std::string k = std::string(settingScopeToString(scope)) + "\\" + std::string(subKey) + "\\" + std::string(val);
        auto it = store.find(k);
        if (it == store.end()) {
            return Result<RegistryDwordState>::ok(RegistryDwordState{false, 0u});
        }
        return Result<RegistryDwordState>::ok(RegistryDwordState{true, it->second});
    }
    Result<void> writeDword(SettingScope scope, std::string_view subKey, std::string_view val, uint32_t v) override {
        const std::string k = std::string(settingScopeToString(scope)) + "\\" + std::string(subKey) + "\\" + std::string(val);
        store[k] = v;
        return Result<void>::ok();
    }
    Result<void> deleteValue(SettingScope scope, std::string_view subKey, std::string_view val) override {
        const std::string k = std::string(settingScopeToString(scope)) + "\\" + std::string(subKey) + "\\" + std::string(val);
        store.erase(k);
        return Result<void>::ok();
    }
};

class MockAppxAdapter final : public IInstalledSoftwareAdapter {
public:
    std::vector<InstalledSoftwareItem> items = {
        InstalledSoftwareItem{
            .id = "appx:Microsoft.BingNews_4.55_x64__8wekyb3d8bbwe",
            .kind = SoftwareKind::AppX,
            .displayName = "Microsoft News",
            .publisher = "Microsoft Corporation",
            .version = "4.55",
            .packageName = "Microsoft.BingNews",
            .packageFullName = "Microsoft.BingNews_4.55_x64__8wekyb3d8bbwe",
        },
        InstalledSoftwareItem{
            .id = "appx:Microsoft.WindowsStore_22401_x64__8wekyb3d8bbwe",
            .kind = SoftwareKind::AppX,
            .displayName = "Microsoft Store",
            .publisher = "Microsoft Corporation",
            .version = "22401",
            .packageName = "Microsoft.WindowsStore",
            .packageFullName = "Microsoft.WindowsStore_22401_x64__8wekyb3d8bbwe",
        },
    };
    Result<std::vector<InstalledSoftwareItem>> enumerateInstalled() const override {
        return Result<std::vector<InstalledSoftwareItem>>::ok(items);
    }
    Result<void> removeSoftware(const InstalledSoftwareItem& item) override {
        std::erase_if(items, [&](const auto& e) { return e.id == item.id; });
        return Result<void>::ok();
    }
};

class OptimizerPageTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit OptimizerPageTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

public slots:
    void applicationAvailable() {
        initOptimizerTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        auto startupSvc = std::make_shared<StartupService>(std::make_shared<MockStartupAdapter>());
        startupVm_ = std::make_unique<lcc::app::StartupViewModel>(std::move(startupSvc), &dialog_);
        startupVm_->refreshSync();

        auto cleanerSvc = std::make_shared<CleanerService>(std::make_shared<MockCleanerAdapter>());
        cleanerVm_ = std::make_unique<lcc::app::CleanerViewModel>(std::move(cleanerSvc), &dialog_);
        cleanerVm_->runDryRunSync();

        auto storageSvc = std::make_shared<StorageAnalyzerService>(std::make_shared<MockStorageAdapter>());
        storageVm_ = std::make_unique<lcc::app::StorageAnalyzerViewModel>(std::move(storageSvc));
        storageVm_->refreshVolumes();
        storageVm_->scanSync(QStringLiteral("C:\\Demo"));

        auto settingsEng = std::make_shared<SettingsEngine>(std::make_shared<MockSettingsAdapter>());
        auto bloatDet = std::make_shared<BloatwareDetector>(std::make_shared<MockAppxAdapter>());
        optimizerVm_ = std::make_unique<lcc::app::OptimizerViewModel>(
            std::move(settingsEng), std::move(bloatDet), &dialog_);
        optimizerVm_->refreshSettingsSync();
        optimizerVm_->refreshBloatwareSync();

        engine->rootContext()->setContextProperty(QStringLiteral("testStartupVm"), startupVm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testCleanerVm"), cleanerVm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testStorageVm"), storageVm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testOptimizerVm"), optimizerVm_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("testConfirmDialog"), &dialog_);
    }

private:
    lcc::app::ConfirmDialogBridge dialog_;
    std::unique_ptr<lcc::app::StartupViewModel> startupVm_;
    std::unique_ptr<lcc::app::CleanerViewModel> cleanerVm_;
    std::unique_ptr<lcc::app::StorageAnalyzerViewModel> storageVm_;
    std::unique_ptr<lcc::app::OptimizerViewModel> optimizerVm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_optimizer_page, OptimizerPageTestSetup)

#include "tst_optimizer_page.moc"
