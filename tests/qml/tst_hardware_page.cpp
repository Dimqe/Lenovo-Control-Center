#include "HardwareInventoryService.hpp"
#include "HardwareViewModel.hpp"
#include "LccSvgIconProvider.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

#include <memory>

static void initHardwareTestResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

class HardwarePageTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit HardwarePageTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

public slots:
    void applicationAvailable() {
        initHardwareTestResources();
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Inter-Regular.ttf"));
        (void)QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf"));
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(QStringLiteral("lcc-icons"), new lcc::app::LccSvgIconProvider());

        lcc::hardware::HardwareAdapters adapters;
        adapters.readSmbios = []() {
            lcc::hardware::SmbiosSnapshot sm;
            sm.majorVersion = 3;
            sm.minorVersion = 5;
            sm.parsedStructureCount = 24;
            sm.bios = {"LENOVO", "KWCN42WW", "08/15/2025"};
            sm.system = {"LENOVO", "82Y9", "Legion Slim 5", "PF4ABCDEF", "SKU_01", "Legion"};
            sm.baseboard = {"LENOVO", "LNVNB161216", "REV1", "BB987654321"};
            lcc::hardware::MemoryDeviceInfo d;
            d.deviceLocator = "DIMM 0";
            d.memoryType = "DDR5";
            d.formFactor = "SODIMM";
            d.sizeBytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
            d.populated = true;
            d.speedMTs = 5600;
            sm.memoryDevices.push_back(d);
            return lcc::Result<lcc::hardware::SmbiosSnapshot>::ok(sm);
        };
        adapters.readCpuTopology = []() {
            lcc::hardware::CpuTopologyInfo cpu;
            cpu.brandName = "AMD Ryzen 7 7840HS";
            cpu.physicalCoreCount = 8;
            cpu.logicalProcessorCount = 16;
            cpu.performanceCoreCount = 8;
            cpu.packageCount = 1;
            cpu.numaNodeCount = 1;
            return lcc::Result<lcc::hardware::CpuTopologyInfo>::ok(cpu);
        };
        adapters.readStorage = []() { return lcc::hardware::StorageInventory{}; };
        adapters.readLenovoOem = [](const std::string&) { return lcc::hardware::LenovoOemInfo{}; };

        auto svc = std::make_shared<lcc::hardware::HardwareInventoryService>(std::move(adapters));
        vm_ = std::make_unique<lcc::app::HardwareViewModel>(std::move(svc));
        vm_->refreshSync();
        engine->rootContext()->setContextProperty(QStringLiteral("testHardwareVm"), vm_.get());
    }

private:
    std::unique_ptr<lcc::app::HardwareViewModel> vm_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_hardware_page, HardwarePageTestSetup)

#include "tst_hardware_page.moc"
