#include "HardwareViewModel.hpp"

#include <QDateTime>
#include <QMetaObject>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <fstream>
#include <utility>

namespace lcc::app {

namespace {

[[nodiscard]] QString orUnavailable(const std::string& s) {
    return s.empty() ? QStringLiteral("Unavailable") : QString::fromUtf8(s);
}

[[nodiscard]] QString formatSerialField(const std::string& raw, bool mask) {
    if (raw.empty()) {
        return QStringLiteral("Unavailable");
    }
    return QString::fromUtf8(mask ? hardware::HardwareInventoryService::maskSerial(raw) : raw);
}

[[nodiscard]] QString formatBytesHuman(uint64_t bytes) {
    if (bytes == 0) {
        return QStringLiteral("Unavailable");
    }
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (static_cast<double>(bytes) >= kGiB) {
        return QString::number(static_cast<double>(bytes) / kGiB, 'f', 1) + QStringLiteral(" GiB");
    }
    if (static_cast<double>(bytes) >= kMiB) {
        return QString::number(static_cast<double>(bytes) / kMiB, 'f', 0) + QStringLiteral(" MiB");
    }
    return QString::number(static_cast<double>(bytes) / kKiB, 'f', 0) + QStringLiteral(" KiB");
}

[[nodiscard]] QString formatOptionalBiosU32(const std::optional<uint32_t>& val, const QString& unit) {
    if (!val.has_value()) {
        return QStringLiteral("Unknown (BIOS)");
    }
    return QString::number(*val) + QStringLiteral(" ") + unit;
}

[[nodiscard]] QString availabilityStr(SensorAvailability a) {
    switch (a) {
        case SensorAvailability::Available: return QStringLiteral("available");
        case SensorAvailability::Stale: return QStringLiteral("stale");
        case SensorAvailability::ReadError:
        case SensorAvailability::TimedOut: return QStringLiteral("error");
        case SensorAvailability::Unavailable:
        default: return QStringLiteral("unavailable");
    }
}

[[nodiscard]] std::filesystem::path defaultExportDir() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!appData.isEmpty()) {
        return std::filesystem::path(appData.toStdWString()) / L"exports";
    }
    return std::filesystem::temp_directory_path() / L"LegionControlCenterExports";
}

} // namespace

HardwareViewModel::HardwareViewModel(
    std::shared_ptr<hardware::HardwareInventoryService> service,
    std::filesystem::path exportDirectory,
    QObject* parent)
    : QObject(parent)
    , service_(std::move(service))
    , exportDirectory_(exportDirectory.empty() ? defaultExportDir() : std::move(exportDirectory)) {}

HardwareViewModel::~HardwareViewModel() {
    shutdown();
}

void HardwareViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    joinWorker();
}

void HardwareViewModel::joinWorker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void HardwareViewModel::refresh() {
    if (shutDown_ || loading_) {
        return;
    }
    if (!service_) {
        state_ = QStringLiteral("unavailable");
        errorMessage_ = QStringLiteral("Hardware inventory service is not configured.");
        emit stateChanged();
        return;
    }

    joinWorker();
    loading_ = true;
    state_ = QStringLiteral("loading");
    errorMessage_.clear();
    emit stateChanged();

    auto svc = service_;
    auto aliveToken = alive_;
    worker_ = std::thread([this, svc = std::move(svc), aliveToken = std::move(aliveToken)]() {
        auto snap = svc->capture();
        if (!aliveToken->load(std::memory_order_acquire)) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, aliveToken, snap = std::move(snap)]() mutable {
                if (!aliveToken->load(std::memory_order_acquire) || shutDown_) {
                    return;
                }
                applySnapshot(std::move(snap));
            },
            Qt::QueuedConnection);
    });
}

void HardwareViewModel::refreshSync() {
    if (shutDown_) {
        return;
    }
    joinWorker();
    if (!service_) {
        state_ = QStringLiteral("unavailable");
        errorMessage_ = QStringLiteral("Hardware inventory service is not configured.");
        emit stateChanged();
        return;
    }
    applySnapshot(service_->capture());
}

void HardwareViewModel::applySnapshot(hardware::HardwareInventorySnapshot snapshot) {
    snapshot_ = std::move(snapshot);
    hasSnapshot_ = true;
    loading_ = false;

    const bool anyData = snapshot_.smbios.has_value()
        || snapshot_.cpu.has_value()
        || !snapshot_.storage.volumes.empty();

    if (anyData) {
        state_ = QStringLiteral("available");
        errorMessage_.clear();
    } else if (snapshot_.smbiosError != ErrorCode::None || snapshot_.cpuError != ErrorCode::None) {
        state_ = QStringLiteral("error");
        errorMessage_ = QStringLiteral("Unable to read SMBIOS and CPU hardware inventory.");
    } else {
        state_ = QStringLiteral("unavailable");
        errorMessage_.clear();
    }

    rebuildDerivedProperties();
    emit stateChanged();
    emit dataChanged();
}

void HardwareViewModel::setMaskSerialNumbers(bool mask) {
    if (maskSerialNumbers_ == mask) {
        return;
    }
    maskSerialNumbers_ = mask;
    emit maskSerialNumbersChanged();
    if (hasSnapshot_) {
        rebuildDerivedProperties();
        emit dataChanged();
    }
}

void HardwareViewModel::setActiveTab(int index) {
    const int clamped = std::clamp(index, 0, 5);
    if (activeTab_ == clamped) {
        return;
    }
    activeTab_ = clamped;
    emit activeTabChanged();
}

QString HardwareViewModel::exportJsonString() const {
    if (!hasSnapshot_) {
        return {};
    }
    return QString::fromUtf8(hardware::HardwareInventoryService::exportJson(
        snapshot_, hardware::ExportOptions{maskSerialNumbers_}));
}

QString HardwareViewModel::exportMarkdownString() const {
    if (!hasSnapshot_) {
        return {};
    }
    return QString::fromUtf8(hardware::HardwareInventoryService::exportMarkdown(
        snapshot_, hardware::ExportOptions{maskSerialNumbers_}));
}

bool HardwareViewModel::exportToFile(const QString& format) {
    if (!hasSnapshot_) {
        lastExportStatus_ = QStringLiteral("No hardware snapshot available to export.");
        emit exportStateChanged();
        emit exportCompleted(false, lastExportStatus_);
        return false;
    }

    const bool isJson = (format.compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0);
    const QString content = isJson ? exportJsonString() : exportMarkdownString();
    const QString ext = isJson ? QStringLiteral(".json") : QStringLiteral(".md");
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString filename = QStringLiteral("hardware_inventory_") + stamp + ext;

    std::error_code ec;
    std::filesystem::create_directories(exportDirectory_, ec);
    if (ec) {
        lastExportStatus_ = QStringLiteral("Failed to create export directory.");
        emit exportStateChanged();
        emit exportCompleted(false, lastExportStatus_);
        return false;
    }

    const std::filesystem::path outPath = exportDirectory_ / filename.toStdWString();
    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        lastExportStatus_ = QStringLiteral("Failed to write export file.");
        emit exportStateChanged();
        emit exportCompleted(false, lastExportStatus_);
        return false;
    }

    const QByteArray utf8 = content.toUtf8();
    ofs.write(utf8.constData(), utf8.size());
    ofs.close();

    if (!ofs) {
        lastExportStatus_ = QStringLiteral("I/O error while saving export file.");
        emit exportStateChanged();
        emit exportCompleted(false, lastExportStatus_);
        return false;
    }

    lastExportPath_ = QString::fromStdWString(outPath.wstring());
    lastExportStatus_ = QStringLiteral("Exported ") + (isJson ? QStringLiteral("JSON") : QStringLiteral("Markdown"))
        + QStringLiteral(" to ") + filename;
    emit exportStateChanged();
    emit exportCompleted(true, lastExportStatus_);
    return true;
}

void HardwareViewModel::rebuildDerivedProperties() {
    // 1. SMBIOS (System, Baseboard, BIOS, Memory)
    smbiosAvailable_ = snapshot_.smbios.has_value();
    memoryModules_.clear();
    memoryPopulatedSlots_ = 0;
    memoryTotalSlots_ = 0;
    memoryTotalText_ = QStringLiteral("Unavailable");
    memoryMaxCapacityText_ = QStringLiteral("Unavailable");

    if (snapshot_.smbios.has_value()) {
        const auto& sm = *snapshot_.smbios;
        smbiosVersion_ = QString::number(sm.majorVersion) + QStringLiteral(".") + QString::number(sm.minorVersion);
        systemManufacturer_ = orUnavailable(sm.system.manufacturer);
        systemProduct_ = orUnavailable(sm.system.productName);
        systemVersion_ = orUnavailable(sm.system.version);
        systemSerial_ = formatSerialField(sm.system.serialNumber, maskSerialNumbers_);
        systemSku_ = orUnavailable(sm.system.skuNumber);
        systemFamily_ = orUnavailable(sm.system.family);

        baseboardManufacturer_ = orUnavailable(sm.baseboard.manufacturer);
        baseboardProduct_ = orUnavailable(sm.baseboard.product);
        baseboardVersion_ = orUnavailable(sm.baseboard.version);
        baseboardSerial_ = formatSerialField(sm.baseboard.serialNumber, maskSerialNumbers_);

        biosVendor_ = orUnavailable(sm.bios.vendor);
        biosVersion_ = orUnavailable(sm.bios.version);
        biosReleaseDate_ = orUnavailable(sm.bios.releaseDate);
        smbiosParsedCount_ = static_cast<int>(sm.parsedStructureCount);
        smbiosMalformedCount_ = static_cast<int>(sm.malformedStructureCount);

        uint64_t totalInstalledBytes = 0;
        memoryTotalSlots_ = static_cast<int>(sm.memoryDevices.size());
        memoryModules_.reserve(static_cast<qsizetype>(sm.memoryDevices.size()));

        for (const auto& d : sm.memoryDevices) {
            if (d.populated) {
                ++memoryPopulatedSlots_;
                totalInstalledBytes += d.sizeBytes;
            }
            QVariantMap m;
            m.insert(QStringLiteral("deviceLocator"), orUnavailable(d.deviceLocator));
            m.insert(QStringLiteral("bankLocator"), orUnavailable(d.bankLocator));
            m.insert(QStringLiteral("manufacturer"), orUnavailable(d.manufacturer));
            m.insert(QStringLiteral("partNumber"), orUnavailable(d.partNumber));
            m.insert(QStringLiteral("serialNumber"), formatSerialField(d.serialNumber, maskSerialNumbers_));
            m.insert(QStringLiteral("memoryType"), orUnavailable(d.memoryType));
            m.insert(QStringLiteral("formFactor"), orUnavailable(d.formFactor));
            m.insert(QStringLiteral("populated"), d.populated);
            m.insert(QStringLiteral("sizeText"), d.populated ? formatBytesHuman(d.sizeBytes) : QStringLiteral("Empty Slot"));
            m.insert(QStringLiteral("speedText"), formatOptionalBiosU32(d.speedMTs, QStringLiteral("MT/s")));
            m.insert(QStringLiteral("configuredSpeedText"), formatOptionalBiosU32(d.configuredSpeedMTs, QStringLiteral("MT/s")));
            m.insert(QStringLiteral("voltageText"), formatOptionalBiosU32(d.configuredVoltageMv, QStringLiteral("mV")));
            memoryModules_.append(m);
        }

        if (totalInstalledBytes > 0) {
            memoryTotalText_ = formatBytesHuman(totalInstalledBytes);
        }
        if (!sm.memoryArrays.empty() && sm.memoryArrays[0].maxCapacityBytes > 0) {
            memoryMaxCapacityText_ = formatBytesHuman(sm.memoryArrays[0].maxCapacityBytes);
        }
    } else {
        smbiosVersion_ = QStringLiteral("Unavailable");
        systemManufacturer_ = QStringLiteral("Unavailable");
        systemProduct_ = QStringLiteral("Unavailable");
        systemVersion_ = QStringLiteral("Unavailable");
        systemSerial_ = QStringLiteral("Unavailable");
        systemSku_ = QStringLiteral("Unavailable");
        systemFamily_ = QStringLiteral("Unavailable");
        baseboardManufacturer_ = QStringLiteral("Unavailable");
        baseboardProduct_ = QStringLiteral("Unavailable");
        baseboardVersion_ = QStringLiteral("Unavailable");
        baseboardSerial_ = QStringLiteral("Unavailable");
        biosVendor_ = QStringLiteral("Unavailable");
        biosVersion_ = QStringLiteral("Unavailable");
        biosReleaseDate_ = QStringLiteral("Unavailable");
        smbiosParsedCount_ = 0;
        smbiosMalformedCount_ = 0;
    }

    // 2. CPU Topology
    cpuAvailable_ = snapshot_.cpu.has_value();
    cpuCaches_.clear();
    if (snapshot_.cpu.has_value()) {
        const auto& c = *snapshot_.cpu;
        cpuBrand_ = orUnavailable(c.brandName);
        cpuIdentifier_ = orUnavailable(c.identifier);
        cpuNominalClockText_ = (c.nominalMhz > 0)
            ? (QString::number(c.nominalMhz) + QStringLiteral(" MHz"))
            : QStringLiteral("Unavailable");
        cpuPackages_ = static_cast<int>(c.packageCount);
        cpuPhysicalCores_ = static_cast<int>(c.physicalCoreCount);
        cpuLogicalProcessors_ = static_cast<int>(c.logicalProcessorCount);
        cpuPerformanceCores_ = static_cast<int>(c.performanceCoreCount);
        cpuEfficiencyCores_ = static_cast<int>(c.efficiencyCoreCount);
        cpuNumaNodes_ = static_cast<int>(c.numaNodeCount);

        cpuCaches_.reserve(static_cast<qsizetype>(c.caches.size()));
        for (const auto& cache : c.caches) {
            QVariantMap cm;
            cm.insert(QStringLiteral("level"), QStringLiteral("L") + QString::number(cache.level));
            cm.insert(QStringLiteral("type"), QString::fromUtf8(cache.type));
            cm.insert(QStringLiteral("sizeText"), formatBytesHuman(cache.sizeBytes));
            cm.insert(QStringLiteral("instanceCount"), static_cast<int>(cache.instanceCount));
            cpuCaches_.append(cm);
        }
    } else {
        cpuBrand_ = QStringLiteral("Unavailable");
        cpuIdentifier_ = QStringLiteral("Unavailable");
        cpuNominalClockText_ = QStringLiteral("Unavailable");
        cpuPackages_ = 0;
        cpuPhysicalCores_ = 0;
        cpuLogicalProcessors_ = 0;
        cpuPerformanceCores_ = 0;
        cpuEfficiencyCores_ = 0;
        cpuNumaNodes_ = 0;
    }

    // 3. Storage
    storageVolumes_.clear();
    storageVolumes_.reserve(static_cast<qsizetype>(snapshot_.storage.volumes.size()));
    for (const auto& v : snapshot_.storage.volumes) {
        QVariantMap vm;
        vm.insert(QStringLiteral("rootPath"), QString::fromUtf8(v.rootPath));
        vm.insert(QStringLiteral("volumeName"), v.volumeName.empty() ? QStringLiteral("Local Volume") : QString::fromUtf8(v.volumeName));
        vm.insert(QStringLiteral("fileSystem"), orUnavailable(v.fileSystem));
        vm.insert(QStringLiteral("driveType"), orUnavailable(v.driveType));
        vm.insert(QStringLiteral("totalText"), v.accessible ? formatBytesHuman(v.totalBytes) : QStringLiteral("Unavailable"));
        vm.insert(QStringLiteral("freeText"), v.accessible ? formatBytesHuman(v.freeBytes) : QStringLiteral("Unavailable"));
        int usedPct = 0;
        if (v.accessible && v.totalBytes > 0 && v.freeBytes <= v.totalBytes) {
            usedPct = static_cast<int>(((v.totalBytes - v.freeBytes) * 100ULL) / v.totalBytes);
        }
        vm.insert(QStringLiteral("usedPercent"), usedPct);
        vm.insert(QStringLiteral("accessible"), v.accessible);
        vm.insert(QStringLiteral("statusText"),
                  v.accessible
                      ? QStringLiteral("Available")
                      : (v.errorCode == ErrorCode::AccessDenied ? QStringLiteral("Access Denied") : QStringLiteral("Unavailable")));
        storageVolumes_.append(vm);
    }
    storageSmartStatus_ = availabilityStr(snapshot_.storage.smartAvailability);
    storageSmartReason_ = QString::fromUtf8(snapshot_.storage.smartUnavailableReason);

    // 4. Lenovo OEM
    isLenovoHardware_ = snapshot_.lenovoOem.isLenovoHardware;
    lenovoWmiStatus_ = availabilityStr(snapshot_.lenovoOem.wmiAvailability);
    lenovoWmiReason_ = QString::fromUtf8(snapshot_.lenovoOem.unavailableReason);
}

} // namespace lcc::app
