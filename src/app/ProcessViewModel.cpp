#include "ProcessViewModel.hpp"

#include <QMetaObject>

#include <utility>

namespace lcc::app {

ProcessViewModel::ProcessViewModel(
    std::shared_ptr<processes::ProcessSnapshotService> service,
    ConfirmDialogBridge* confirmDialog,
    int pollIntervalMs,
    QObject* parent)
    : QObject(parent)
    , service_(std::move(service))
    , confirmDialog_(confirmDialog)
    , pollIntervalMs_(pollIntervalMs > 50 ? pollIntervalMs : 1000) {
    proxyModel_.setSourceModel(&sourceModel_);
    pollTimer_.setInterval(pollIntervalMs_);
    connect(&pollTimer_, &QTimer::timeout, this, &ProcessViewModel::refreshNow);
}

ProcessViewModel::~ProcessViewModel() {
    shutdown();
}

void ProcessViewModel::startPolling() {
    if (shutDown_) {
        return;
    }
    refreshNow();
    if (!pollTimer_.isActive()) {
        pollTimer_.start();
    }
}

void ProcessViewModel::stopPolling() {
    pollTimer_.stop();
}

void ProcessViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    pollTimer_.stop();
    alive_->store(false, std::memory_order_release);
    joinWorker();
}

void ProcessViewModel::joinWorker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ProcessViewModel::refreshNow() {
    if (shutDown_ || !service_) {
        return;
    }
    bool expected = false;
    if (!snapshotInFlight_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    joinWorker();
    auto svc = service_;
    auto aliveToken = alive_;
    worker_ = std::thread([this, svc = std::move(svc), aliveToken = std::move(aliveToken)]() {
        auto res = svc->captureSnapshot();
        if (!aliveToken->load(std::memory_order_acquire)) {
            snapshotInFlight_.store(false, std::memory_order_release);
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, aliveToken, res = std::move(res)]() mutable {
                snapshotInFlight_.store(false, std::memory_order_release);
                if (!aliveToken->load(std::memory_order_acquire) || shutDown_) {
                    return;
                }
                if (res.hasValue()) {
                    sourceModel_.applySnapshot(std::move(res).value());
                    syncInspectorFromSelection();
                    emit snapshotUpdated();
                } else {
                    setStatusMessage(QString::fromUtf8(res.error().message), true);
                }
            },
            Qt::QueuedConnection);
    });
}

void ProcessViewModel::refreshSync() {
    if (shutDown_ || !service_) {
        return;
    }
    joinWorker();
    auto res = service_->captureSnapshot();
    if (res.hasValue()) {
        sourceModel_.applySnapshot(std::move(res).value());
        syncInspectorFromSelection();
        emit snapshotUpdated();
    } else {
        setStatusMessage(QString::fromUtf8(res.error().message), true);
    }
}

void ProcessViewModel::selectProcess(uint pid, qulonglong creationTime) {
    selectedPid_ = static_cast<uint32_t>(pid);
    selectedCreationTime_ = static_cast<uint64_t>(creationTime);
    hasSelection_ = (sourceModel_.findByIdentity(selectedPid_, selectedCreationTime_) != nullptr);
    syncInspectorFromSelection();
}

void ProcessViewModel::selectProcessByKey(uint pid, const QString& creationTimeKey) {
    bool ok = false;
    const qulonglong parsed = creationTimeKey.toULongLong(&ok, 10);
    if (!ok) {
        clearSelection();
        return;
    }
    selectProcess(pid, parsed);
}

void ProcessViewModel::clearSelection() {
    if (!hasSelection_) {
        return;
    }
    hasSelection_ = false;
    selectedPid_ = 0;
    selectedCreationTime_ = 0;
    selectedName_.clear();
    selectedPath_.clear();
    selectedPublisher_.clear();
    selectedSignatureText_.clear();
    selectedCpuText_.clear();
    selectedMemoryText_.clear();
    selectedDiskText_.clear();
    selectedPriority_ = static_cast<int>(ProcessPriority::Normal);
    selectedPriorityText_ = QStringLiteral("Normal");
    selectedElevated_ = false;
    selectedProtected_ = false;
    emit selectionChanged();
}

void ProcessViewModel::syncInspectorFromSelection() {
    if (!hasSelection_) {
        return;
    }
    const ProcessInfo* p = sourceModel_.findByIdentity(selectedPid_, selectedCreationTime_);
    if (p == nullptr) {
        clearSelection();
        return;
    }

    selectedName_ = QString::fromUtf8(p->name);
    selectedPath_ = p->executablePath.empty()
        ? QStringLiteral("Unavailable (Protected / Access Denied)")
        : QString::fromUtf8(p->executablePath);
    selectedPublisher_ = p->publisher.empty() ? QStringLiteral("Unknown") : QString::fromUtf8(p->publisher);
    selectedSignatureText_ = ProcessTableModel::signatureToText(p->signature);
    selectedCpuText_ = QString::number(p->cpuPercent, 'f', 1) + QStringLiteral("%");
    selectedMemoryText_ = ProcessTableModel::formatMemoryMb(p->privateWorkingSetBytes);
    selectedDiskText_ = ProcessTableModel::formatDiskIo(p->diskReadBytesPerSec + p->diskWriteBytesPerSec);
    selectedPriority_ = static_cast<int>(p->priority);
    selectedPriorityText_ = ProcessTableModel::priorityToText(p->priority);
    selectedElevated_ = p->elevated;
    selectedProtected_ = p->isProtectedCritical;
    emit selectionChanged();
}

void ProcessViewModel::setStatusMessage(QString msg, bool isError) {
    lastStatusMessage_ = std::move(msg);
    lastStatusIsError_ = isError;
    emit actionMessageChanged();
}

void ProcessViewModel::requestTerminateSelected(bool gracefulFirst) {
    if (!hasSelection_) {
        return;
    }
    if (selectedProtected_) {
        setStatusMessage(QStringLiteral("Blocked: target is a protected critical process."), true);
        return;
    }

    const uint32_t pid = selectedPid_;
    const uint64_t ctime = selectedCreationTime_;
    const QString name = selectedName_;

    if (confirmDialog_ != nullptr) {
        ConfirmDialogRequest req;
        req.title = QStringLiteral("Terminate Process");
        req.description = QStringLiteral("End process ") + name + QStringLiteral(" (PID ") + QString::number(pid) + QStringLiteral(")? Unsaved work may be lost.");
        req.riskLevel = QStringLiteral("destructive");
        req.requiresElevation = selectedElevated_;
        req.reversible = false;
        req.targetSummary = name + QStringLiteral(" (PID ") + QString::number(pid) + QStringLiteral(")");
        req.confirmText = QStringLiteral("End Process");
        req.diffItems = QVariantList{
            QVariantMap{
                {QStringLiteral("target"), QStringLiteral("Process")},
                {QStringLiteral("oldValue"), QStringLiteral("Running")},
                {QStringLiteral("newValue"), QStringLiteral("Terminated")},
            }
        };
        req.onResolved = [this, pid, ctime, gracefulFirst](bool confirmed) {
            if (confirmed) {
                executeTerminate(pid, ctime, gracefulFirst);
            }
        };
        (void)confirmDialog_->requestConfirmation(std::move(req));
    } else {
        executeTerminate(pid, ctime, gracefulFirst);
    }
}

void ProcessViewModel::requestSetPrioritySelected(int priorityValue) {
    if (!hasSelection_) {
        return;
    }
    if (selectedProtected_) {
        setStatusMessage(QStringLiteral("Blocked: cannot modify priority of a protected critical process."), true);
        return;
    }
    if (priorityValue < static_cast<int>(ProcessPriority::Idle)
        || priorityValue > static_cast<int>(ProcessPriority::High)) {
        setStatusMessage(QStringLiteral("Blocked: invalid or forbidden priority class (Realtime is disallowed)."), true);
        return;
    }

    const auto targetPrio = static_cast<ProcessPriority>(priorityValue);
    const uint32_t pid = selectedPid_;
    const uint64_t ctime = selectedCreationTime_;
    const QString name = selectedName_;
    const QString oldText = selectedPriorityText_;
    const QString newText = ProcessTableModel::priorityToText(targetPrio);

    if (confirmDialog_ != nullptr) {
        ConfirmDialogRequest req;
        req.title = QStringLiteral("Change Process Priority");
        req.description = QStringLiteral("Update scheduling priority for ") + name + QStringLiteral(" (PID ") + QString::number(pid) + QStringLiteral(").");
        req.riskLevel = QStringLiteral("caution");
        req.requiresElevation = selectedElevated_;
        req.reversible = true;
        req.targetSummary = name + QStringLiteral(" (PID ") + QString::number(pid) + QStringLiteral(")");
        req.confirmText = QStringLiteral("Apply Priority");
        req.diffItems = QVariantList{
            QVariantMap{
                {QStringLiteral("target"), QStringLiteral("Priority Class")},
                {QStringLiteral("oldValue"), oldText},
                {QStringLiteral("newValue"), newText},
            }
        };
        req.onResolved = [this, pid, ctime, targetPrio](bool confirmed) {
            if (confirmed) {
                executeSetPriority(pid, ctime, targetPrio);
            }
        };
        (void)confirmDialog_->requestConfirmation(std::move(req));
    } else {
        executeSetPriority(pid, ctime, targetPrio);
    }
}

void ProcessViewModel::executeTerminate(uint32_t pid, uint64_t creationTime, bool gracefulFirst) {
    if (!service_) {
        return;
    }
    auto res = service_->terminateProcess(pid, creationTime, gracefulFirst);
    if (res.hasValue()) {
        setStatusMessage(QStringLiteral("Terminated PID ") + QString::number(pid), false);
        refreshSync();
    } else {
        setStatusMessage(QString::fromUtf8(res.error().message), true);
    }
}

void ProcessViewModel::executeSetPriority(uint32_t pid, uint64_t creationTime, ProcessPriority priority) {
    if (!service_) {
        return;
    }
    auto res = service_->setPriorityClass(pid, creationTime, priority);
    if (res.hasValue()) {
        setStatusMessage(
            QStringLiteral("Updated PID ") + QString::number(pid) + QStringLiteral(" priority to ")
                + ProcessTableModel::priorityToText(priority),
            false);
        refreshSync();
    } else {
        setStatusMessage(QString::fromUtf8(res.error().message), true);
    }
}

} // namespace lcc::app
