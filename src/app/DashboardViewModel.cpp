#include "DashboardViewModel.hpp"

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <optional>

namespace lcc::app {

namespace {

constexpr const char* kUnavailableStr = "Unavailable";

[[nodiscard]] QString statusToString(SensorAvailability status) {
    switch (status) {
        case SensorAvailability::Available:
            return QStringLiteral("available");
        case SensorAvailability::Stale:
            return QStringLiteral("stale");
        case SensorAvailability::ReadError:
        case SensorAvailability::TimedOut:
            return QStringLiteral("error");
        case SensorAvailability::Unavailable:
        default:
            return QStringLiteral("unavailable");
    }
}

[[nodiscard]] bool isUsableSample(const SensorSample* s) noexcept {
    return s != nullptr
        && (s->status == SensorAvailability::Available || s->status == SensorAvailability::Stale)
        && std::isfinite(s->value);
}

[[nodiscard]] QString formatScalar(const SensorSample* s, int decimals, const QString& suffix) {
    if (s == nullptr || s->status == SensorAvailability::Unavailable) {
        return QString::fromLatin1(kUnavailableStr);
    }
    if (s->status == SensorAvailability::ReadError || s->status == SensorAvailability::TimedOut) {
        return QStringLiteral("Error");
    }
    if (!std::isfinite(s->value)) {
        return QString::fromLatin1(kUnavailableStr);
    }
    return QString::number(s->value, 'f', decimals) + suffix;
}

[[nodiscard]] const SensorSample* findSample(
    const std::unordered_map<std::string, SensorSample>& samples,
    const char* key) noexcept {
    const auto it = samples.find(key);
    return (it != samples.end()) ? &it->second : nullptr;
}

} // namespace

DashboardViewModel::DashboardViewModel(
    std::shared_ptr<ITelemetryHub> telemetryHub,
    QString gpuName,
    QString gpuDriverVersion,
    bool nvmlAvailable,
    int flushIntervalMs,
    QObject* parent)
    : QObject(parent)
    , telemetryHub_(std::move(telemetryHub))
    , flushIntervalMs_(std::max(10, flushIntervalMs))
    , nvmlAvailable_(nvmlAvailable)
    , gpuName_(gpuName.isEmpty() ? QStringLiteral("Unavailable") : std::move(gpuName))
    , gpuDriverVersion_(gpuDriverVersion.isEmpty() ? QStringLiteral("Unavailable") : std::move(gpuDriverVersion)) {
    flushTimer_.setSingleShot(true);
    connect(&flushTimer_, &QTimer::timeout, this, &DashboardViewModel::performUiFlush);

    if (telemetryHub_) {
        subscriptionId_ = telemetryHub_->subscribe(
            [this](const std::vector<SensorSample>& batch) {
                onWorkerSamples(batch);
            });
    }

    rebuildDerivedProperties();
}

DashboardViewModel::~DashboardViewModel() {
    shutdown();
}

void DashboardViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    flushTimer_.stop();

    if (telemetryHub_ && subscriptionId_ != 0) {
        telemetryHub_->unsubscribe(subscriptionId_);
        subscriptionId_ = 0;
    }
    dirty_.store(false, std::memory_order_release);
    flushQueued_.store(false, std::memory_order_release);
}

void DashboardViewModel::setGpuMetadata(QString name, QString driverVersion, bool nvmlAvailable) {
    nvmlAvailable_ = nvmlAvailable;
    gpuName_ = name.isEmpty() ? QStringLiteral("Unavailable") : std::move(name);
    gpuDriverVersion_ = driverVersion.isEmpty() ? QStringLiteral("Unavailable") : std::move(driverVersion);
    emit telemetryUpdated();
}

void DashboardViewModel::setHistoryWindowSeconds(int seconds) {
    int normalized = 60;
    if (seconds >= 600) {
        normalized = 600;
    } else if (seconds >= 300) {
        normalized = 300;
    }
    if (historyWindowSeconds_ == normalized) {
        return;
    }
    historyWindowSeconds_ = normalized;
    emit historyWindowChanged();
    rebuildDerivedProperties();
    emit telemetryUpdated();
}

void DashboardViewModel::flushNow() {
    if (shutDown_) {
        return;
    }
    flushTimer_.stop();
    performUiFlush();
}

void DashboardViewModel::onWorkerSamples(const std::vector<SensorSample>& samples) {
    if (samples.empty()) {
        return;
    }
    {
        std::scoped_lock lock(stagingMutex_);
        for (const auto& s : samples) {
            stagingSamples_[s.sensorId] = s;
        }
    }
    dirty_.store(true, std::memory_order_release);

    bool expected = false;
    if (flushQueued_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        QMetaObject::invokeMethod(this, &DashboardViewModel::scheduleUiFlush, Qt::QueuedConnection);
    }
}

void DashboardViewModel::scheduleUiFlush() {
    flushQueued_.store(false, std::memory_order_release);
    if (shutDown_ || !dirty_.load(std::memory_order_acquire)) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!hasFlushedOnce_) {
        performUiFlush();
        return;
    }

    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFlushTime_).count();
    if (elapsedMs >= flushIntervalMs_) {
        performUiFlush();
    } else if (!flushTimer_.isActive()) {
        const int remainingMs = static_cast<int>(std::max<int64_t>(1, flushIntervalMs_ - elapsedMs));
        flushTimer_.start(remainingMs);
    }
}

void DashboardViewModel::performUiFlush() {
    if (shutDown_) {
        return;
    }

    {
        std::scoped_lock lock(stagingMutex_);
        for (auto& [key, val] : stagingSamples_) {
            uiSamples_[key] = std::move(val);
        }
        stagingSamples_.clear();
        dirty_.store(false, std::memory_order_release);
    }

    lastFlushTime_ = std::chrono::steady_clock::now();
    hasFlushedOnce_ = true;

    rebuildDerivedProperties();
    emit telemetryUpdated();
}

QVariantList DashboardViewModel::readHistoryValues(std::string_view sensorId) const {
    QVariantList result;
    if (!telemetryHub_) {
        return result;
    }
    const auto samples = telemetryHub_->history(sensorId, static_cast<size_t>(historyWindowSeconds_));
    result.reserve(static_cast<qsizetype>(samples.size()));
    for (const auto& s : samples) {
        if ((s.status == SensorAvailability::Available || s.status == SensorAvailability::Stale)
            && std::isfinite(s.value)) {
            result.append(s.value);
        }
    }
    return result;
}

void DashboardViewModel::rebuildDerivedProperties() {
    bool anyStale = false;
    for (const auto& [_, sample] : uiSamples_) {
        if (sample.status == SensorAvailability::Stale) {
            anyStale = true;
            break;
        }
    }
    hasStaleSensors_ = anyStale;

    // 1. CPU KPI
    const SensorSample* cpuUtil = findSample(uiSamples_, "cpu.pdh.utilization");
    const SensorSample* cpuMhz = findSample(uiSamples_, "cpu.ntpower.current_mhz");
    cpuLoadText_ = formatScalar(cpuUtil, 0, QStringLiteral("%"));
    cpuStatus_ = cpuUtil ? statusToString(cpuUtil->status) : QStringLiteral("unavailable");
    if (isUsableSample(cpuMhz)) {
        cpuSubText_ = QString::number(cpuMhz->value / 1000.0, 'f', 2) + QStringLiteral(" GHz");
    } else {
        cpuSubText_ = QStringLiteral("Freq: Unavailable");
    }
    cpuHistory_ = readHistoryValues("cpu.pdh.utilization");

    // 2. GPU KPI (prefer NVML, fallback to PDH GPU)
    const SensorSample* nvmlUtil = findSample(uiSamples_, "gpu.nvml.0.utilization.gpu");
    const SensorSample* pdhGpuUtil = findSample(uiSamples_, "gpu.pdh.utilization");
    const bool useNvmlLoad = isUsableSample(nvmlUtil);
    const SensorSample* activeGpuLoad = useNvmlLoad ? nvmlUtil : (pdhGpuUtil ? pdhGpuUtil : nvmlUtil);
    gpuLoadText_ = formatScalar(activeGpuLoad, 0, QStringLiteral("%"));
    gpuStatus_ = activeGpuLoad ? statusToString(activeGpuLoad->status) : QStringLiteral("unavailable");
    gpuHistory_ = readHistoryValues(useNvmlLoad ? "gpu.nvml.0.utilization.gpu" : "gpu.pdh.utilization");
    if (gpuHistory_.isEmpty() && useNvmlLoad) {
        gpuHistory_ = readHistoryValues("gpu.pdh.utilization");
    }

    const SensorSample* gpuTemp = findSample(uiSamples_, "gpu.nvml.0.temp");
    const SensorSample* gpuPower = findSample(uiSamples_, "gpu.nvml.0.power.usage");
    if (isUsableSample(gpuTemp) && isUsableSample(gpuPower)) {
        gpuSubText_ = QString::number(gpuTemp->value, 'f', 0) + QStringLiteral(" °C · ")
            + QString::number(gpuPower->value, 'f', 1) + QStringLiteral(" W");
    } else if (isUsableSample(gpuTemp)) {
        gpuSubText_ = QString::number(gpuTemp->value, 'f', 0) + QStringLiteral(" °C");
    } else if (const SensorSample* pdhVram = findSample(uiSamples_, "gpu.pdh.vram_dedicated_mb");
               isUsableSample(pdhVram)) {
        gpuSubText_ = QString::number(pdhVram->value, 'f', 0) + QStringLiteral(" MB VRAM (PDH)");
    } else {
        gpuSubText_ = QString::fromLatin1(kUnavailableStr);
    }

    // 3. RAM KPI
    const SensorSample* ramPct = findSample(uiSamples_, "memory.winapi.load_pct");
    const SensorSample* ramUsed = findSample(uiSamples_, "memory.winapi.used_mb");
    const SensorSample* ramTotal = findSample(uiSamples_, "memory.winapi.total_mb");
    ramLoadText_ = formatScalar(ramPct, 0, QStringLiteral("%"));
    ramStatus_ = ramPct ? statusToString(ramPct->status) : QStringLiteral("unavailable");
    if (isUsableSample(ramUsed) && isUsableSample(ramTotal)) {
        ramSubText_ = QString::number(ramUsed->value / 1024.0, 'f', 1) + QStringLiteral(" / ")
            + QString::number(ramTotal->value / 1024.0, 'f', 1) + QStringLiteral(" GB");
    } else {
        ramSubText_ = QString::fromLatin1(kUnavailableStr);
    }
    ramHistory_ = readHistoryValues("memory.winapi.load_pct");

    // 4. Disk KPI
    const SensorSample* diskAct = findSample(uiSamples_, "storage.pdh.active_pct");
    const SensorSample* diskRead = findSample(uiSamples_, "storage.pdh.read_mbs");
    const SensorSample* diskWrite = findSample(uiSamples_, "storage.pdh.write_mbs");
    diskActiveText_ = formatScalar(diskAct, 0, QStringLiteral("%"));
    diskStatus_ = diskAct ? statusToString(diskAct->status) : QStringLiteral("unavailable");
    if (isUsableSample(diskRead) && isUsableSample(diskWrite)) {
        diskSubText_ = QStringLiteral("R ") + QString::number(diskRead->value, 'f', 1)
            + QStringLiteral(" · W ") + QString::number(diskWrite->value, 'f', 1) + QStringLiteral(" MB/s");
    } else {
        diskSubText_ = QString::fromLatin1(kUnavailableStr);
    }
    diskHistory_ = readHistoryValues("storage.pdh.active_pct");

    // 5. Detailed NVML GPU metrics
    if (nvmlUtil != nullptr && nvmlUtil->status == SensorAvailability::Available) {
        nvmlAvailable_ = true;
    }

    const SensorSample* gpuMemUtil = findSample(uiSamples_, "gpu.nvml.0.utilization.memory");
    gpuMemUtilText_ = formatScalar(gpuMemUtil, 0, QStringLiteral("%"));

    gpuTempText_ = formatScalar(gpuTemp, 0, QStringLiteral(" °C"));
    gpuTempStatus_ = gpuTemp ? statusToString(gpuTemp->status) : QStringLiteral("unavailable");

    const SensorSample* gpuHotspot = findSample(uiSamples_, "gpu.nvml.0.temp.hotspot");
    gpuHotspotText_ = formatScalar(gpuHotspot, 0, QStringLiteral(" °C"));
    gpuHotspotStatus_ = gpuHotspot ? statusToString(gpuHotspot->status) : QStringLiteral("unavailable");

    const SensorSample* gpuMemTemp = findSample(uiSamples_, "gpu.nvml.0.temp.memory");
    gpuMemTempText_ = formatScalar(gpuMemTemp, 0, QStringLiteral(" °C"));
    gpuMemTempStatus_ = gpuMemTemp ? statusToString(gpuMemTemp->status) : QStringLiteral("unavailable");

    const SensorSample* vramTotal = findSample(uiSamples_, "gpu.nvml.0.vram.total");
    const SensorSample* vramUsed = findSample(uiSamples_, "gpu.nvml.0.vram.used");
    const SensorSample* vramFree = findSample(uiSamples_, "gpu.nvml.0.vram.free");
    const SensorSample* vramReserved = findSample(uiSamples_, "gpu.nvml.0.vram.reserved");
    if (isUsableSample(vramUsed) && isUsableSample(vramTotal)) {
        gpuVramText_ = QString::number(vramUsed->value, 'f', 0) + QStringLiteral(" / ")
            + QString::number(vramTotal->value, 'f', 0) + QStringLiteral(" MiB");
        gpuVramStatus_ = statusToString(vramUsed->status);
    } else {
        gpuVramText_ = QString::fromLatin1(kUnavailableStr);
        gpuVramStatus_ = vramUsed ? statusToString(vramUsed->status) : QStringLiteral("unavailable");
    }
    if (isUsableSample(vramFree)) {
        const QString resPart = isUsableSample(vramReserved)
            ? (QString::number(vramReserved->value, 'f', 0) + QStringLiteral(" MiB"))
            : QString::fromLatin1(kUnavailableStr);
        gpuVramDetailText_ = QStringLiteral("Free ") + QString::number(vramFree->value, 'f', 0)
            + QStringLiteral(" MiB · Reserved ") + resPart;
    } else {
        gpuVramDetailText_ = QString::fromLatin1(kUnavailableStr);
    }

    const SensorSample* clkGfx = findSample(uiSamples_, "gpu.nvml.0.clock.graphics");
    const SensorSample* clkGfxMax = findSample(uiSamples_, "gpu.nvml.0.clock.graphics.max");
    if (isUsableSample(clkGfx)) {
        gpuClockGraphicsText_ = QString::number(clkGfx->value, 'f', 0) + QStringLiteral(" MHz");
        if (isUsableSample(clkGfxMax)) {
            gpuClockGraphicsText_ += QStringLiteral(" (Max ")
                + QString::number(clkGfxMax->value, 'f', 0) + QStringLiteral(")");
        }
    } else {
        gpuClockGraphicsText_ = formatScalar(clkGfx, 0, QStringLiteral(" MHz"));
    }

    const SensorSample* clkMem = findSample(uiSamples_, "gpu.nvml.0.clock.memory");
    const SensorSample* clkMemMax = findSample(uiSamples_, "gpu.nvml.0.clock.memory.max");
    if (isUsableSample(clkMem)) {
        gpuClockMemoryText_ = QString::number(clkMem->value, 'f', 0) + QStringLiteral(" MHz");
        if (isUsableSample(clkMemMax)) {
            gpuClockMemoryText_ += QStringLiteral(" (Max ")
                + QString::number(clkMemMax->value, 'f', 0) + QStringLiteral(")");
        }
    } else {
        gpuClockMemoryText_ = formatScalar(clkMem, 0, QStringLiteral(" MHz"));
    }

    gpuClockSmText_ = formatScalar(findSample(uiSamples_, "gpu.nvml.0.clock.sm"), 0, QStringLiteral(" MHz"));
    gpuClockVideoText_ = formatScalar(findSample(uiSamples_, "gpu.nvml.0.clock.video"), 0, QStringLiteral(" MHz"));

    const SensorSample* gpuPowerLimit = findSample(uiSamples_, "gpu.nvml.0.power.limit");
    if (isUsableSample(gpuPower)) {
        gpuPowerText_ = QString::number(gpuPower->value, 'f', 1) + QStringLiteral(" W");
        if (isUsableSample(gpuPowerLimit)) {
            gpuPowerText_ += QStringLiteral(" / ") + QString::number(gpuPowerLimit->value, 'f', 0) + QStringLiteral(" W");
        }
        gpuPowerStatus_ = statusToString(gpuPower->status);
    } else {
        gpuPowerText_ = formatScalar(gpuPower, 1, QStringLiteral(" W"));
        gpuPowerStatus_ = gpuPower ? statusToString(gpuPower->status) : QStringLiteral("unavailable");
    }

    const SensorSample* pAvg = findSample(uiSamples_, "gpu.nvml.0.power.average");
    const SensorSample* pInst = findSample(uiSamples_, "gpu.nvml.0.power.instant");
    if (isUsableSample(pAvg) || isUsableSample(pInst)) {
        gpuPowerExtraText_ = QStringLiteral("Avg ") + formatScalar(pAvg, 1, QStringLiteral(" W"))
            + QStringLiteral(" · Inst ") + formatScalar(pInst, 1, QStringLiteral(" W"));
    } else {
        gpuPowerExtraText_ = QString::fromLatin1(kUnavailableStr);
    }

    const SensorSample* gpuFan = findSample(uiSamples_, "gpu.nvml.0.fan.speed");
    gpuFanSpeedText_ = formatScalar(gpuFan, 0, QStringLiteral("%"));
    gpuFanSpeedStatus_ = gpuFan ? statusToString(gpuFan->status) : QStringLiteral("unavailable");

    const SensorSample* pcieGen = findSample(uiSamples_, "gpu.nvml.0.pcie.gen");
    const SensorSample* pcieWidth = findSample(uiSamples_, "gpu.nvml.0.pcie.width");
    const SensorSample* pcieTx = findSample(uiSamples_, "gpu.nvml.0.pcie.tx");
    const SensorSample* pcieRx = findSample(uiSamples_, "gpu.nvml.0.pcie.rx");
    if (isUsableSample(pcieGen) && isUsableSample(pcieWidth)) {
        gpuPcieText_ = QStringLiteral("Gen ") + QString::number(pcieGen->value, 'f', 0)
            + QStringLiteral(" x") + QString::number(pcieWidth->value, 'f', 0);
        if (isUsableSample(pcieTx) && isUsableSample(pcieRx)) {
            gpuPcieText_ += QStringLiteral(" · TX ")
                + QString::number(pcieTx->value / 1024.0, 'f', 1)
                + QStringLiteral(" / RX ")
                + QString::number(pcieRx->value / 1024.0, 'f', 1) + QStringLiteral(" MB/s");
        }
    } else {
        gpuPcieText_ = QString::fromLatin1(kUnavailableStr);
    }

    const SensorSample* pstate = findSample(uiSamples_, "gpu.nvml.0.pstate");
    if (isUsableSample(pstate)) {
        gpuPstateText_ = QStringLiteral("P") + QString::number(static_cast<int>(std::llround(pstate->value)));
    } else {
        gpuPstateText_ = formatScalar(pstate, 0, QString{});
    }

    // 6. System status (Network, Power/Battery, Provider health)
    const SensorSample* netRecv = findSample(uiSamples_, "system.pdh.net_recv_mbs");
    const SensorSample* netSent = findSample(uiSamples_, "system.pdh.net_sent_mbs");
    if (isUsableSample(netRecv) && isUsableSample(netSent)) {
        netThroughputText_ = QStringLiteral("DL ") + QString::number(netRecv->value, 'f', 2)
            + QStringLiteral(" · UL ") + QString::number(netSent->value, 'f', 2) + QStringLiteral(" MB/s");
    } else {
        netThroughputText_ = QString::fromLatin1(kUnavailableStr);
    }

    const SensorSample* acOnline = findSample(uiSamples_, "power.winapi.ac_online");
    const SensorSample* battPct = findSample(uiSamples_, "power.winapi.battery_pct");
    if (isUsableSample(acOnline)) {
        powerSourceText_ = (acOnline->value >= 0.5) ? QStringLiteral("AC Power") : QStringLiteral("Battery");
        if (isUsableSample(battPct)) {
            powerSourceText_ += QStringLiteral(" · ") + QString::number(battPct->value, 'f', 0) + QStringLiteral("%");
        }
    } else {
        powerSourceText_ = QString::fromLatin1(kUnavailableStr);
    }

    providerHealthList_.clear();
    QString errSummary;
    if (telemetryHub_) {
        const auto health = telemetryHub_->providerHealth();
        providerHealthList_.reserve(static_cast<qsizetype>(health.size()));
        for (const auto& h : health) {
            QVariantMap entry;
            entry.insert(QStringLiteral("providerId"), QString::fromUtf8(h.providerId));
            entry.insert(QStringLiteral("available"), h.available);
            entry.insert(QStringLiteral("circuitOpen"), h.circuitOpen);
            entry.insert(QStringLiteral("consecutiveTimeouts"), static_cast<int>(h.consecutiveTimeouts));
            providerHealthList_.append(entry);

            if (h.circuitOpen) {
                if (!errSummary.isEmpty()) errSummary += QStringLiteral("; ");
                errSummary += QString::fromUtf8(h.providerId) + QStringLiteral(" circuit open");
            }
        }
    }
    lastErrorSummary_ = errSummary;
}

} // namespace lcc::app
