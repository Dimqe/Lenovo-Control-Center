#pragma once

#include "lcc/contracts/ITelemetryHub.hpp"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace lcc::app {

/// Coalesced (<= 1 Hz) ViewModel bridging ITelemetryHub worker threads to DashboardPage.qml.
///
/// Threading:
/// - ITelemetryHub callbacks run on worker threads and only copy samples into a
///   mutex-protected staging map + atomic dirty flag (zero direct Qt property mutation).
/// - All Q_PROPERTY reads and signal emissions happen strictly on the UI thread via QTimer.
class DashboardViewModel final : public QObject {
    Q_OBJECT

    // History window selector (60s = 1m, 300s = 5m, 600s = 10m)
    Q_PROPERTY(int historyWindowSeconds READ historyWindowSeconds WRITE setHistoryWindowSeconds NOTIFY historyWindowChanged)

    // 4 KPI Cards
    Q_PROPERTY(QString cpuLoadText READ cpuLoadText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString cpuSubText READ cpuSubText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString cpuStatus READ cpuStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QVariantList cpuHistory READ cpuHistory NOTIFY telemetryUpdated)

    Q_PROPERTY(QString gpuLoadText READ gpuLoadText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuSubText READ gpuSubText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuStatus READ gpuStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QVariantList gpuHistory READ gpuHistory NOTIFY telemetryUpdated)

    Q_PROPERTY(QString ramLoadText READ ramLoadText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString ramSubText READ ramSubText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString ramStatus READ ramStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QVariantList ramHistory READ ramHistory NOTIFY telemetryUpdated)

    Q_PROPERTY(QString diskActiveText READ diskActiveText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString diskSubText READ diskSubText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString diskStatus READ diskStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QVariantList diskHistory READ diskHistory NOTIFY telemetryUpdated)

    // Detailed NVIDIA GPU metrics (NvmlGpuProvider, with honest Unavailable states)
    Q_PROPERTY(bool nvmlAvailable READ nvmlAvailable NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuName READ gpuName NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuDriverVersion READ gpuDriverVersion NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuMemUtilText READ gpuMemUtilText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuTempText READ gpuTempText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuTempStatus READ gpuTempStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuHotspotText READ gpuHotspotText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuHotspotStatus READ gpuHotspotStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuMemTempText READ gpuMemTempText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuMemTempStatus READ gpuMemTempStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuVramText READ gpuVramText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuVramDetailText READ gpuVramDetailText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuVramStatus READ gpuVramStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuClockGraphicsText READ gpuClockGraphicsText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuClockMemoryText READ gpuClockMemoryText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuClockSmText READ gpuClockSmText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuClockVideoText READ gpuClockVideoText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuPowerText READ gpuPowerText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuPowerExtraText READ gpuPowerExtraText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuPowerStatus READ gpuPowerStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuFanSpeedText READ gpuFanSpeedText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuFanSpeedStatus READ gpuFanSpeedStatus NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuPcieText READ gpuPcieText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString gpuPstateText READ gpuPstateText NOTIFY telemetryUpdated)

    // System & Sensor Bridge status
    Q_PROPERTY(QString netThroughputText READ netThroughputText NOTIFY telemetryUpdated)
    Q_PROPERTY(QString powerSourceText READ powerSourceText NOTIFY telemetryUpdated)
    Q_PROPERTY(QVariantList providerHealthList READ providerHealthList NOTIFY telemetryUpdated)
    Q_PROPERTY(QString sensorBridgeStatusText READ sensorBridgeStatusText CONSTANT)
    Q_PROPERTY(bool hasStaleSensors READ hasStaleSensors NOTIFY telemetryUpdated)
    Q_PROPERTY(QString lastErrorSummary READ lastErrorSummary NOTIFY telemetryUpdated)

public:
    explicit DashboardViewModel(
        std::shared_ptr<ITelemetryHub> telemetryHub,
        QString gpuName = {},
        QString gpuDriverVersion = {},
        bool nvmlAvailable = false,
        int flushIntervalMs = 1000,
        QObject* parent = nullptr);

    ~DashboardViewModel() override;

    DashboardViewModel(const DashboardViewModel&) = delete;
    DashboardViewModel& operator=(const DashboardViewModel&) = delete;

    /// Unsubscribes from ITelemetryHub and stops the UI coalescing timer. Idempotent.
    void shutdown();

    /// Updates static GPU metadata (e.g. if NVML initializes after ViewModel creation).
    void setGpuMetadata(QString name, QString driverVersion, bool nvmlAvailable);

    /// Forces an immediate UI flush of any staged samples (primarily for deterministic tests).
    Q_INVOKABLE void flushNow();

    [[nodiscard]] int historyWindowSeconds() const noexcept { return historyWindowSeconds_; }
    void setHistoryWindowSeconds(int seconds);

    [[nodiscard]] QString cpuLoadText() const { return cpuLoadText_; }
    [[nodiscard]] QString cpuSubText() const { return cpuSubText_; }
    [[nodiscard]] QString cpuStatus() const { return cpuStatus_; }
    [[nodiscard]] QVariantList cpuHistory() const { return cpuHistory_; }

    [[nodiscard]] QString gpuLoadText() const { return gpuLoadText_; }
    [[nodiscard]] QString gpuSubText() const { return gpuSubText_; }
    [[nodiscard]] QString gpuStatus() const { return gpuStatus_; }
    [[nodiscard]] QVariantList gpuHistory() const { return gpuHistory_; }

    [[nodiscard]] QString ramLoadText() const { return ramLoadText_; }
    [[nodiscard]] QString ramSubText() const { return ramSubText_; }
    [[nodiscard]] QString ramStatus() const { return ramStatus_; }
    [[nodiscard]] QVariantList ramHistory() const { return ramHistory_; }

    [[nodiscard]] QString diskActiveText() const { return diskActiveText_; }
    [[nodiscard]] QString diskSubText() const { return diskSubText_; }
    [[nodiscard]] QString diskStatus() const { return diskStatus_; }
    [[nodiscard]] QVariantList diskHistory() const { return diskHistory_; }

    [[nodiscard]] bool nvmlAvailable() const noexcept { return nvmlAvailable_; }
    [[nodiscard]] QString gpuName() const { return gpuName_; }
    [[nodiscard]] QString gpuDriverVersion() const { return gpuDriverVersion_; }
    [[nodiscard]] QString gpuMemUtilText() const { return gpuMemUtilText_; }
    [[nodiscard]] QString gpuTempText() const { return gpuTempText_; }
    [[nodiscard]] QString gpuTempStatus() const { return gpuTempStatus_; }
    [[nodiscard]] QString gpuHotspotText() const { return gpuHotspotText_; }
    [[nodiscard]] QString gpuHotspotStatus() const { return gpuHotspotStatus_; }
    [[nodiscard]] QString gpuMemTempText() const { return gpuMemTempText_; }
    [[nodiscard]] QString gpuMemTempStatus() const { return gpuMemTempStatus_; }
    [[nodiscard]] QString gpuVramText() const { return gpuVramText_; }
    [[nodiscard]] QString gpuVramDetailText() const { return gpuVramDetailText_; }
    [[nodiscard]] QString gpuVramStatus() const { return gpuVramStatus_; }
    [[nodiscard]] QString gpuClockGraphicsText() const { return gpuClockGraphicsText_; }
    [[nodiscard]] QString gpuClockMemoryText() const { return gpuClockMemoryText_; }
    [[nodiscard]] QString gpuClockSmText() const { return gpuClockSmText_; }
    [[nodiscard]] QString gpuClockVideoText() const { return gpuClockVideoText_; }
    [[nodiscard]] QString gpuPowerText() const { return gpuPowerText_; }
    [[nodiscard]] QString gpuPowerExtraText() const { return gpuPowerExtraText_; }
    [[nodiscard]] QString gpuPowerStatus() const { return gpuPowerStatus_; }
    [[nodiscard]] QString gpuFanSpeedText() const { return gpuFanSpeedText_; }
    [[nodiscard]] QString gpuFanSpeedStatus() const { return gpuFanSpeedStatus_; }
    [[nodiscard]] QString gpuPcieText() const { return gpuPcieText_; }
    [[nodiscard]] QString gpuPstateText() const { return gpuPstateText_; }

    [[nodiscard]] QString netThroughputText() const { return netThroughputText_; }
    [[nodiscard]] QString powerSourceText() const { return powerSourceText_; }
    [[nodiscard]] QVariantList providerHealthList() const { return providerHealthList_; }
    [[nodiscard]] QString sensorBridgeStatusText() const { return QStringLiteral("Not Installed (Opt-In)"); }
    [[nodiscard]] bool hasStaleSensors() const noexcept { return hasStaleSensors_; }
    [[nodiscard]] QString lastErrorSummary() const { return lastErrorSummary_; }

signals:
    void telemetryUpdated();
    void historyWindowChanged();

private:
    void onWorkerSamples(const std::vector<SensorSample>& samples);
    void scheduleUiFlush();
    void performUiFlush();
    void rebuildDerivedProperties();
    [[nodiscard]] QVariantList readHistoryValues(std::string_view sensorId) const;

    std::shared_ptr<ITelemetryHub> telemetryHub_;
    uint64_t subscriptionId_{0};
    int flushIntervalMs_{1000};
    QTimer flushTimer_;
    std::chrono::steady_clock::time_point lastFlushTime_{};
    bool hasFlushedOnce_{false};
    bool shutDown_{false};

    mutable std::mutex stagingMutex_;
    std::unordered_map<std::string, SensorSample> stagingSamples_;
    std::atomic<bool> dirty_{false};
    std::atomic<bool> flushQueued_{false};

    // UI-thread committed snapshot
    std::unordered_map<std::string, SensorSample> uiSamples_;
    int historyWindowSeconds_{60};

    // Derived UI strings & histories
    QString cpuLoadText_{QStringLiteral("Unavailable")};
    QString cpuSubText_{QStringLiteral("Unavailable")};
    QString cpuStatus_{QStringLiteral("unavailable")};
    QVariantList cpuHistory_;

    QString gpuLoadText_{QStringLiteral("Unavailable")};
    QString gpuSubText_{QStringLiteral("Unavailable")};
    QString gpuStatus_{QStringLiteral("unavailable")};
    QVariantList gpuHistory_;

    QString ramLoadText_{QStringLiteral("Unavailable")};
    QString ramSubText_{QStringLiteral("Unavailable")};
    QString ramStatus_{QStringLiteral("unavailable")};
    QVariantList ramHistory_;

    QString diskActiveText_{QStringLiteral("Unavailable")};
    QString diskSubText_{QStringLiteral("Unavailable")};
    QString diskStatus_{QStringLiteral("unavailable")};
    QVariantList diskHistory_;

    bool nvmlAvailable_{false};
    QString gpuName_{QStringLiteral("Unavailable")};
    QString gpuDriverVersion_{QStringLiteral("Unavailable")};
    QString gpuMemUtilText_{QStringLiteral("Unavailable")};
    QString gpuTempText_{QStringLiteral("Unavailable")};
    QString gpuTempStatus_{QStringLiteral("unavailable")};
    QString gpuHotspotText_{QStringLiteral("Unavailable")};
    QString gpuHotspotStatus_{QStringLiteral("unavailable")};
    QString gpuMemTempText_{QStringLiteral("Unavailable")};
    QString gpuMemTempStatus_{QStringLiteral("unavailable")};
    QString gpuVramText_{QStringLiteral("Unavailable")};
    QString gpuVramDetailText_{QStringLiteral("Unavailable")};
    QString gpuVramStatus_{QStringLiteral("unavailable")};
    QString gpuClockGraphicsText_{QStringLiteral("Unavailable")};
    QString gpuClockMemoryText_{QStringLiteral("Unavailable")};
    QString gpuClockSmText_{QStringLiteral("Unavailable")};
    QString gpuClockVideoText_{QStringLiteral("Unavailable")};
    QString gpuPowerText_{QStringLiteral("Unavailable")};
    QString gpuPowerExtraText_{QStringLiteral("Unavailable")};
    QString gpuPowerStatus_{QStringLiteral("unavailable")};
    QString gpuFanSpeedText_{QStringLiteral("Unavailable")};
    QString gpuFanSpeedStatus_{QStringLiteral("unavailable")};
    QString gpuPcieText_{QStringLiteral("Unavailable")};
    QString gpuPstateText_{QStringLiteral("Unavailable")};

    QString netThroughputText_{QStringLiteral("Unavailable")};
    QString powerSourceText_{QStringLiteral("Unavailable")};
    QVariantList providerHealthList_;
    bool hasStaleSensors_{false};
    QString lastErrorSummary_;
};

} // namespace lcc::app
