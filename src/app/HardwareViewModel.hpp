#pragma once

#include "HardwareInventoryService.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

namespace lcc::app {

/// Layer 2 ViewModel for HardwarePage.qml backed by HardwareInventoryService (LCC-012).
/// Runs hardware inventory capture off the UI thread, exposes structured properties for
/// all 6 hardware tabs, supports serial masking by default, and exports JSON/Markdown.
class HardwareViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString state READ state NOTIFY stateChanged) // "loading" | "available" | "unavailable" | "error"
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)
    Q_PROPERTY(bool maskSerialNumbers READ maskSerialNumbers WRITE setMaskSerialNumbers NOTIFY maskSerialNumbersChanged)
    Q_PROPERTY(int activeTab READ activeTab WRITE setActiveTab NOTIFY activeTabChanged)
    Q_PROPERTY(QString lastExportPath READ lastExportPath NOTIFY exportStateChanged)
    Q_PROPERTY(QString lastExportStatus READ lastExportStatus NOTIFY exportStateChanged)

    // Tab 0: System, Baseboard & BIOS
    Q_PROPERTY(bool smbiosAvailable READ smbiosAvailable NOTIFY dataChanged)
    Q_PROPERTY(QString smbiosVersion READ smbiosVersion NOTIFY dataChanged)
    Q_PROPERTY(QString systemManufacturer READ systemManufacturer NOTIFY dataChanged)
    Q_PROPERTY(QString systemProduct READ systemProduct NOTIFY dataChanged)
    Q_PROPERTY(QString systemVersion READ systemVersion NOTIFY dataChanged)
    Q_PROPERTY(QString systemSerial READ systemSerial NOTIFY dataChanged)
    Q_PROPERTY(QString systemSku READ systemSku NOTIFY dataChanged)
    Q_PROPERTY(QString systemFamily READ systemFamily NOTIFY dataChanged)
    Q_PROPERTY(QString baseboardManufacturer READ baseboardManufacturer NOTIFY dataChanged)
    Q_PROPERTY(QString baseboardProduct READ baseboardProduct NOTIFY dataChanged)
    Q_PROPERTY(QString baseboardVersion READ baseboardVersion NOTIFY dataChanged)
    Q_PROPERTY(QString baseboardSerial READ baseboardSerial NOTIFY dataChanged)
    Q_PROPERTY(QString biosVendor READ biosVendor NOTIFY dataChanged)
    Q_PROPERTY(QString biosVersion READ biosVersion NOTIFY dataChanged)
    Q_PROPERTY(QString biosReleaseDate READ biosReleaseDate NOTIFY dataChanged)
    Q_PROPERTY(int smbiosParsedCount READ smbiosParsedCount NOTIFY dataChanged)
    Q_PROPERTY(int smbiosMalformedCount READ smbiosMalformedCount NOTIFY dataChanged)

    // Tab 1: CPU
    Q_PROPERTY(bool cpuAvailable READ cpuAvailable NOTIFY dataChanged)
    Q_PROPERTY(QString cpuBrand READ cpuBrand NOTIFY dataChanged)
    Q_PROPERTY(QString cpuIdentifier READ cpuIdentifier NOTIFY dataChanged)
    Q_PROPERTY(QString cpuNominalClockText READ cpuNominalClockText NOTIFY dataChanged)
    Q_PROPERTY(int cpuPackages READ cpuPackages NOTIFY dataChanged)
    Q_PROPERTY(int cpuPhysicalCores READ cpuPhysicalCores NOTIFY dataChanged)
    Q_PROPERTY(int cpuLogicalProcessors READ cpuLogicalProcessors NOTIFY dataChanged)
    Q_PROPERTY(int cpuPerformanceCores READ cpuPerformanceCores NOTIFY dataChanged)
    Q_PROPERTY(int cpuEfficiencyCores READ cpuEfficiencyCores NOTIFY dataChanged)
    Q_PROPERTY(int cpuNumaNodes READ cpuNumaNodes NOTIFY dataChanged)
    Q_PROPERTY(QVariantList cpuCaches READ cpuCaches NOTIFY dataChanged)

    // Tab 2: Memory (SMBIOS Type 17 — static firmware configuration)
    Q_PROPERTY(QString memoryTotalText READ memoryTotalText NOTIFY dataChanged)
    Q_PROPERTY(QString memoryMaxCapacityText READ memoryMaxCapacityText NOTIFY dataChanged)
    Q_PROPERTY(int memoryPopulatedSlots READ memoryPopulatedSlots NOTIFY dataChanged)
    Q_PROPERTY(int memoryTotalSlots READ memoryTotalSlots NOTIFY dataChanged)
    Q_PROPERTY(QVariantList memoryModules READ memoryModules NOTIFY dataChanged)

    // Tab 3: Storage
    Q_PROPERTY(QVariantList storageVolumes READ storageVolumes NOTIFY dataChanged)
    Q_PROPERTY(QString storageSmartStatus READ storageSmartStatus NOTIFY dataChanged)
    Q_PROPERTY(QString storageSmartReason READ storageSmartReason NOTIFY dataChanged)

    // Tab 4 & 5: OEM & Sensors
    Q_PROPERTY(bool isLenovoHardware READ isLenovoHardware NOTIFY dataChanged)
    Q_PROPERTY(QString lenovoWmiStatus READ lenovoWmiStatus NOTIFY dataChanged)
    Q_PROPERTY(QString lenovoWmiReason READ lenovoWmiReason NOTIFY dataChanged)
    Q_PROPERTY(QString sensorBridgeStatus READ sensorBridgeStatus CONSTANT)

public:
    explicit HardwareViewModel(
        std::shared_ptr<hardware::HardwareInventoryService> service,
        std::filesystem::path exportDirectory = {},
        QObject* parent = nullptr);

    ~HardwareViewModel() override;

    HardwareViewModel(const HardwareViewModel&) = delete;
    HardwareViewModel& operator=(const HardwareViewModel&) = delete;

    /// Cancels/joins any background capture worker before destruction. Idempotent.
    void shutdown();

    /// Triggers an asynchronous hardware inventory refresh off the UI thread.
    Q_INVOKABLE void refresh();

    /// Synchronous refresh (primarily for deterministic unit tests).
    void refreshSync();

    /// Returns JSON/Markdown report strings using current maskSerialNumbers setting.
    Q_INVOKABLE QString exportJsonString() const;
    Q_INVOKABLE QString exportMarkdownString() const;

    /// Exports diagnostic report to disk ("json" or "markdown"). Returns true on success.
    Q_INVOKABLE bool exportToFile(const QString& format);

    [[nodiscard]] bool loading() const noexcept { return loading_; }
    [[nodiscard]] QString state() const { return state_; }
    [[nodiscard]] QString errorMessage() const { return errorMessage_; }

    [[nodiscard]] bool maskSerialNumbers() const noexcept { return maskSerialNumbers_; }
    void setMaskSerialNumbers(bool mask);

    [[nodiscard]] int activeTab() const noexcept { return activeTab_; }
    void setActiveTab(int index);

    [[nodiscard]] QString lastExportPath() const { return lastExportPath_; }
    [[nodiscard]] QString lastExportStatus() const { return lastExportStatus_; }

    [[nodiscard]] bool smbiosAvailable() const noexcept { return smbiosAvailable_; }
    [[nodiscard]] QString smbiosVersion() const { return smbiosVersion_; }
    [[nodiscard]] QString systemManufacturer() const { return systemManufacturer_; }
    [[nodiscard]] QString systemProduct() const { return systemProduct_; }
    [[nodiscard]] QString systemVersion() const { return systemVersion_; }
    [[nodiscard]] QString systemSerial() const { return systemSerial_; }
    [[nodiscard]] QString systemSku() const { return systemSku_; }
    [[nodiscard]] QString systemFamily() const { return systemFamily_; }
    [[nodiscard]] QString baseboardManufacturer() const { return baseboardManufacturer_; }
    [[nodiscard]] QString baseboardProduct() const { return baseboardProduct_; }
    [[nodiscard]] QString baseboardVersion() const { return baseboardVersion_; }
    [[nodiscard]] QString baseboardSerial() const { return baseboardSerial_; }
    [[nodiscard]] QString biosVendor() const { return biosVendor_; }
    [[nodiscard]] QString biosVersion() const { return biosVersion_; }
    [[nodiscard]] QString biosReleaseDate() const { return biosReleaseDate_; }
    [[nodiscard]] int smbiosParsedCount() const noexcept { return smbiosParsedCount_; }
    [[nodiscard]] int smbiosMalformedCount() const noexcept { return smbiosMalformedCount_; }

    [[nodiscard]] bool cpuAvailable() const noexcept { return cpuAvailable_; }
    [[nodiscard]] QString cpuBrand() const { return cpuBrand_; }
    [[nodiscard]] QString cpuIdentifier() const { return cpuIdentifier_; }
    [[nodiscard]] QString cpuNominalClockText() const { return cpuNominalClockText_; }
    [[nodiscard]] int cpuPackages() const noexcept { return cpuPackages_; }
    [[nodiscard]] int cpuPhysicalCores() const noexcept { return cpuPhysicalCores_; }
    [[nodiscard]] int cpuLogicalProcessors() const noexcept { return cpuLogicalProcessors_; }
    [[nodiscard]] int cpuPerformanceCores() const noexcept { return cpuPerformanceCores_; }
    [[nodiscard]] int cpuEfficiencyCores() const noexcept { return cpuEfficiencyCores_; }
    [[nodiscard]] int cpuNumaNodes() const noexcept { return cpuNumaNodes_; }
    [[nodiscard]] QVariantList cpuCaches() const { return cpuCaches_; }

    [[nodiscard]] QString memoryTotalText() const { return memoryTotalText_; }
    [[nodiscard]] QString memoryMaxCapacityText() const { return memoryMaxCapacityText_; }
    [[nodiscard]] int memoryPopulatedSlots() const noexcept { return memoryPopulatedSlots_; }
    [[nodiscard]] int memoryTotalSlots() const noexcept { return memoryTotalSlots_; }
    [[nodiscard]] QVariantList memoryModules() const { return memoryModules_; }

    [[nodiscard]] QVariantList storageVolumes() const { return storageVolumes_; }
    [[nodiscard]] QString storageSmartStatus() const { return storageSmartStatus_; }
    [[nodiscard]] QString storageSmartReason() const { return storageSmartReason_; }

    [[nodiscard]] bool isLenovoHardware() const noexcept { return isLenovoHardware_; }
    [[nodiscard]] QString lenovoWmiStatus() const { return lenovoWmiStatus_; }
    [[nodiscard]] QString lenovoWmiReason() const { return lenovoWmiReason_; }
    [[nodiscard]] QString sensorBridgeStatus() const { return QStringLiteral("Not Installed (Opt-In)"); }

signals:
    void stateChanged();
    void dataChanged();
    void maskSerialNumbersChanged();
    void activeTabChanged();
    void exportStateChanged();
    void exportCompleted(bool success, const QString& message);

private:
    void applySnapshot(hardware::HardwareInventorySnapshot snapshot);
    void rebuildDerivedProperties();
    void joinWorker();

    std::shared_ptr<hardware::HardwareInventoryService> service_;
    std::filesystem::path exportDirectory_;
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::thread worker_;
    bool shutDown_{false};

    bool hasSnapshot_{false};
    hardware::HardwareInventorySnapshot snapshot_{};

    bool loading_{false};
    QString state_{QStringLiteral("unavailable")};
    QString errorMessage_;
    bool maskSerialNumbers_{true};
    int activeTab_{0};
    QString lastExportPath_;
    QString lastExportStatus_;

    bool smbiosAvailable_{false};
    QString smbiosVersion_{QStringLiteral("Unavailable")};
    QString systemManufacturer_{QStringLiteral("Unavailable")};
    QString systemProduct_{QStringLiteral("Unavailable")};
    QString systemVersion_{QStringLiteral("Unavailable")};
    QString systemSerial_{QStringLiteral("Unavailable")};
    QString systemSku_{QStringLiteral("Unavailable")};
    QString systemFamily_{QStringLiteral("Unavailable")};
    QString baseboardManufacturer_{QStringLiteral("Unavailable")};
    QString baseboardProduct_{QStringLiteral("Unavailable")};
    QString baseboardVersion_{QStringLiteral("Unavailable")};
    QString baseboardSerial_{QStringLiteral("Unavailable")};
    QString biosVendor_{QStringLiteral("Unavailable")};
    QString biosVersion_{QStringLiteral("Unavailable")};
    QString biosReleaseDate_{QStringLiteral("Unavailable")};
    int smbiosParsedCount_{0};
    int smbiosMalformedCount_{0};

    bool cpuAvailable_{false};
    QString cpuBrand_{QStringLiteral("Unavailable")};
    QString cpuIdentifier_{QStringLiteral("Unavailable")};
    QString cpuNominalClockText_{QStringLiteral("Unavailable")};
    int cpuPackages_{0};
    int cpuPhysicalCores_{0};
    int cpuLogicalProcessors_{0};
    int cpuPerformanceCores_{0};
    int cpuEfficiencyCores_{0};
    int cpuNumaNodes_{0};
    QVariantList cpuCaches_;

    QString memoryTotalText_{QStringLiteral("Unavailable")};
    QString memoryMaxCapacityText_{QStringLiteral("Unavailable")};
    int memoryPopulatedSlots_{0};
    int memoryTotalSlots_{0};
    QVariantList memoryModules_;

    QVariantList storageVolumes_;
    QString storageSmartStatus_{QStringLiteral("unavailable")};
    QString storageSmartReason_{QStringLiteral("Deferred: blocked by unverified Research Spike RS-03")};

    bool isLenovoHardware_{false};
    QString lenovoWmiStatus_{QStringLiteral("unavailable")};
    QString lenovoWmiReason_{QStringLiteral("Deferred: blocked by unverified Research Spike RS-06")};
};

} // namespace lcc::app
