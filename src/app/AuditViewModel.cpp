#include "AuditViewModel.hpp"

#include "lcc/services/ActionCoordinator.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMetaObject>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <utility>

namespace lcc::app {

namespace {

QString formatJsonValue(const QJsonValue& value) {
    if (value.isUndefined()) {
        return QStringLiteral("(unset)");
    }
    if (value.isNull()) {
        return QStringLiteral("null");
    }
    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (value.isDouble()) {
        return QString::number(value.toDouble(), 'g', 12);
    }
    if (value.isString()) {
        return value.toString();
    }
    if (value.isObject()) {
        return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
    }
    if (value.isArray()) {
        return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
    }
    return {};
}

QString compactOrRawJson(const std::string& rawJson) {
    if (rawJson.empty()) {
        return {};
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(rawJson), &err);
    if (err.error == QJsonParseError::NoError && !doc.isNull()) {
        return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
    }
    return QString::fromUtf8(rawJson.data(), static_cast<qsizetype>(rawJson.size())).trimmed();
}

} // namespace

// ============================================================================
// AuditTableModel
// ============================================================================

AuditTableModel::AuditTableModel(QObject* parent)
    : QAbstractTableModel(parent) {}

void AuditTableModel::setEntries(std::vector<lcc::AuditEntry> entries) {
    beginResetModel();
    entries_ = std::move(entries);
    endResetModel();
}

int AuditTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

int AuditTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant AuditTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || role != Qt::DisplayRole) {
        return {};
    }
    const int row = index.row();
    if (row < 0 || row >= static_cast<int>(entries_.size())) {
        return {};
    }

    const lcc::AuditEntry& entry = entries_[static_cast<size_t>(row)];
    switch (index.column()) {
        case TimeColumn:
            return formatTimestampUtc(entry.timestampUtcMs);
        case ModuleColumn:
            return QString::fromUtf8(entry.module.data(), static_cast<qsizetype>(entry.module.size()));
        case ActionColumn:
            return QString::fromUtf8(entry.action.data(), static_cast<qsizetype>(entry.action.size()));
        case TargetColumn:
            return QString::fromUtf8(entry.target.data(), static_cast<qsizetype>(entry.target.size()));
        case StatusColumn:
            return statusLabel(entry.resultStatus);
        case RollbackColumn:
            return rollbackStateLabel(entry);
        default:
            return {};
    }
}

QVariant AuditTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
        case TimeColumn:
            return QStringLiteral("Time (UTC)");
        case ModuleColumn:
            return QStringLiteral("Module");
        case ActionColumn:
            return QStringLiteral("Action");
        case TargetColumn:
            return QStringLiteral("Target");
        case StatusColumn:
            return QStringLiteral("Status");
        case RollbackColumn:
            return QStringLiteral("Rollback");
        default:
            return {};
    }
}

QString AuditTableModel::formatTimestampUtc(int64_t timestampUtcMs) {
    if (timestampUtcMs <= 0) {
        return QStringLiteral("--");
    }
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(timestampUtcMs, QTimeZone::utc());
    return dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString AuditTableModel::statusKey(lcc::AuditResult status) {
    switch (status) {
        case lcc::AuditResult::Pending:
            return QStringLiteral("pending");
        case lcc::AuditResult::Success:
            return QStringLiteral("success");
        case lcc::AuditResult::PartialSuccess:
            return QStringLiteral("partial_success");
        case lcc::AuditResult::Failed:
            return QStringLiteral("failed");
        case lcc::AuditResult::Cancelled:
            return QStringLiteral("cancelled");
        case lcc::AuditResult::SystemReboot:
            return QStringLiteral("system_reboot");
    }
    return QStringLiteral("failed");
}

QString AuditTableModel::statusLabel(lcc::AuditResult status) {
    switch (status) {
        case lcc::AuditResult::Pending:
            return QStringLiteral("Pending");
        case lcc::AuditResult::Success:
            return QStringLiteral("Success");
        case lcc::AuditResult::PartialSuccess:
            return QStringLiteral("Partial Success");
        case lcc::AuditResult::Failed:
            return QStringLiteral("Failed");
        case lcc::AuditResult::Cancelled:
            return QStringLiteral("Cancelled");
        case lcc::AuditResult::SystemReboot:
            return QStringLiteral("System Reboot");
    }
    return QStringLiteral("Unknown");
}

QString AuditTableModel::statusVariant(lcc::AuditResult status) {
    switch (status) {
        case lcc::AuditResult::Pending:
            return QStringLiteral("info");
        case lcc::AuditResult::Success:
            return QStringLiteral("ok");
        case lcc::AuditResult::PartialSuccess:
            return QStringLiteral("warn");
        case lcc::AuditResult::Failed:
            return QStringLiteral("danger");
        case lcc::AuditResult::Cancelled:
            return QStringLiteral("neutral");
        case lcc::AuditResult::SystemReboot:
            return QStringLiteral("warn");
    }
    return QStringLiteral("neutral");
}

QString AuditTableModel::rollbackStateLabel(const lcc::AuditEntry& entry) {
    if (entry.rolledBack) {
        return QStringLiteral("Rolled Back");
    }
    return entry.reversible ? QStringLiteral("Reversible") : QStringLiteral("Irreversible");
}

// ============================================================================
// AuditViewModel
// ============================================================================

AuditViewModel::AuditViewModel(
    std::shared_ptr<lcc::IAuditRepository> auditRepository,
    std::shared_ptr<lcc::RollbackEngine> rollbackEngine,
    std::shared_ptr<lcc::EventBus> eventBus,
    ConfirmDialogBridge* confirmBridge,
    QObject* parent)
    : QObject(parent),
      auditRepository_(std::move(auditRepository)),
      rollbackEngine_(std::move(rollbackEngine)),
      eventBus_(std::move(eventBus)),
      confirmBridge_(confirmBridge),
      tableModel_(new AuditTableModel(this)) {
    startWorker();

    if (eventBus_) {
        auditChangedSub_ = eventBus_->subscribe<lcc::AuditEntryChangedEvent>(
            [this](const lcc::AuditEntryChangedEvent&) {
                if (shuttingDown_.load(std::memory_order_acquire)) {
                    return;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this]() {
                        if (!shuttingDown_.load(std::memory_order_acquire)) {
                            refresh();
                        }
                    },
                    Qt::QueuedConnection);
            });
    }
}

AuditViewModel::~AuditViewModel() {
    shuttingDown_.store(true, std::memory_order_release);
    auditChangedSub_.reset();
    stopWorker();
}

void AuditViewModel::startWorker() {
    workerThread_ = std::jthread([this](std::stop_token stopToken) {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock lock(queueMutex_);
                queueCv_.wait(lock, stopToken, [this]() {
                    return !taskQueue_.empty() || shuttingDown_.load(std::memory_order_acquire);
                });
                if (stopToken.stop_requested() || shuttingDown_.load(std::memory_order_acquire)) {
                    if (taskQueue_.empty()) {
                        break;
                    }
                    // Discard remaining queued tasks on shutdown so UI exit is immediate.
                    taskQueue_.clear();
                    break;
                }
                task = std::move(taskQueue_.front());
                taskQueue_.pop_front();
            }
            if (task) {
                task();
            }
        }
    });
}

void AuditViewModel::stopWorker() {
    shuttingDown_.store(true, std::memory_order_release);
    workerThread_.request_stop();
    queueCv_.notify_all();
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
}

void AuditViewModel::enqueueWorkerTask(std::function<void()> task) {
    if (shuttingDown_.load(std::memory_order_acquire)) {
        return;
    }
    {
        std::scoped_lock lock(queueMutex_);
        taskQueue_.push_back(std::move(task));
    }
    queueCv_.notify_one();
}

void AuditViewModel::setConfirmDialogBridge(ConfirmDialogBridge* bridge) {
    confirmBridge_ = bridge;
}

QVariantList AuditViewModel::availableModules() const {
    QVariantList result;
    QVariantMap allOpt;
    allOpt.insert(QStringLiteral("label"), QStringLiteral("All Modules"));
    allOpt.insert(QStringLiteral("value"), QStringLiteral("all"));
    result.append(allOpt);

    QStringList modules;
    QSet<QString> seen;
    for (const auto& entry : allEntries_) {
        const QString mod = QString::fromUtf8(entry.module.data(), static_cast<qsizetype>(entry.module.size())).trimmed();
        if (!mod.isEmpty()) {
            const QString key = mod.toLower();
            if (!seen.contains(key)) {
                seen.insert(key);
                modules.append(key);
            }
        }
    }
    std::sort(modules.begin(), modules.end());

    for (const QString& mod : modules) {
        QString display = mod;
        if (!display.isEmpty()) {
            display[0] = display[0].toUpper();
        }
        QVariantMap item;
        item.insert(QStringLiteral("label"), display);
        item.insert(QStringLiteral("value"), mod);
        result.append(item);
    }
    return result;
}

QVariantList AuditViewModel::availableStatuses() const {
    static const struct StatusOption {
        const char* label;
        const char* value;
    } kOptions[] = {
        {"All Statuses", "all"},
        {"Success", "success"},
        {"Partial Success", "partial_success"},
        {"System Reboot", "system_reboot"},
        {"Failed", "failed"},
        {"Cancelled", "cancelled"},
        {"Pending", "pending"},
    };

    QVariantList list;
    for (const auto& opt : kOptions) {
        QVariantMap item;
        item.insert(QStringLiteral("label"), QString::fromLatin1(opt.label));
        item.insert(QStringLiteral("value"), QString::fromLatin1(opt.value));
        list.append(item);
    }
    return list;
}

bool AuditViewModel::hasSelection() const noexcept {
    return selectedRow_ >= 0 && selectedRow_ < tableModel_->rowCount();
}

qint64 AuditViewModel::selectedEntryId() const noexcept {
    if (!hasSelection()) {
        return 0;
    }
    return static_cast<qint64>(tableModel_->entries()[static_cast<size_t>(selectedRow_)].id);
}

QVariantMap AuditViewModel::selectedEntry() const {
    if (!hasSelection()) {
        return {};
    }
    const lcc::AuditEntry& entry = tableModel_->entries()[static_cast<size_t>(selectedRow_)];
    const QString target = QString::fromUtf8(entry.target.data(), static_cast<qsizetype>(entry.target.size()));
    const QString action = QString::fromUtf8(entry.action.data(), static_cast<qsizetype>(entry.action.size()));

    QVariantMap map;
    map.insert(QStringLiteral("id"), static_cast<qint64>(entry.id));
    map.insert(QStringLiteral("timestampUtcMs"), static_cast<qint64>(entry.timestampUtcMs));
    map.insert(QStringLiteral("timestamp"), AuditTableModel::formatTimestampUtc(entry.timestampUtcMs));
    map.insert(QStringLiteral("module"), QString::fromUtf8(entry.module.data(), static_cast<qsizetype>(entry.module.size())));
    map.insert(QStringLiteral("action"), action);
    map.insert(QStringLiteral("target"), target);
    map.insert(QStringLiteral("status"), AuditTableModel::statusKey(entry.resultStatus));
    map.insert(QStringLiteral("statusLabel"), AuditTableModel::statusLabel(entry.resultStatus));
    map.insert(QStringLiteral("statusVariant"), AuditTableModel::statusVariant(entry.resultStatus));
    map.insert(QStringLiteral("elevated"), entry.elevated);
    map.insert(QStringLiteral("reversible"), entry.reversible);
    map.insert(QStringLiteral("rolledBack"), entry.rolledBack);
    map.insert(QStringLiteral("rollbackStateLabel"), AuditTableModel::rollbackStateLabel(entry));
    map.insert(QStringLiteral("errorMessage"), QString::fromUtf8(entry.errorMessage.data(), static_cast<qsizetype>(entry.errorMessage.size())));
    map.insert(QStringLiteral("previousStateJson"), QString::fromUtf8(entry.previousStateJson.data(), static_cast<qsizetype>(entry.previousStateJson.size())));
    map.insert(QStringLiteral("newStateJson"), QString::fromUtf8(entry.newStateJson.data(), static_cast<qsizetype>(entry.newStateJson.size())));
    map.insert(QStringLiteral("previousStatePretty"), prettyPrintJson(entry.previousStateJson));
    map.insert(QStringLiteral("newStatePretty"), prettyPrintJson(entry.newStateJson));
    map.insert(
        QStringLiteral("diffItems"),
        buildDiffItems(entry.previousStateJson, entry.newStateJson, target.isEmpty() ? action : target, false));
    return map;
}

bool AuditViewModel::canRollbackSelected() const noexcept {
    if (!hasSelection() || rollbackBusy_) {
        return false;
    }
    const lcc::AuditEntry& entry = tableModel_->entries()[static_cast<size_t>(selectedRow_)];
    return entry.reversible && !entry.rolledBack;
}

void AuditViewModel::setModuleFilter(const QString& module) {
    const QString normalized = module.trimmed().isEmpty() ? QStringLiteral("all") : module.trimmed().toLower();
    if (moduleFilter_ == normalized) {
        return;
    }
    const int64_t prevId = selectedEntryId();
    moduleFilter_ = normalized;
    emit filtersChanged();
    applyFiltersAndSort(prevId);
}

void AuditViewModel::setStatusFilter(const QString& status) {
    const QString normalized = status.trimmed().isEmpty() ? QStringLiteral("all") : status.trimmed().toLower();
    if (statusFilter_ == normalized) {
        return;
    }
    const int64_t prevId = selectedEntryId();
    statusFilter_ = normalized;
    emit filtersChanged();
    applyFiltersAndSort(prevId);
}

void AuditViewModel::setSearchQuery(const QString& query) {
    if (searchQuery_ == query) {
        return;
    }
    const int64_t prevId = selectedEntryId();
    searchQuery_ = query;
    emit filtersChanged();
    applyFiltersAndSort(prevId);
}

void AuditViewModel::clearFilters() {
    const bool changed = (moduleFilter_ != QStringLiteral("all"))
        || (statusFilter_ != QStringLiteral("all"))
        || !searchQuery_.isEmpty();
    if (!changed) {
        return;
    }
    const int64_t prevId = selectedEntryId();
    moduleFilter_ = QStringLiteral("all");
    statusFilter_ = QStringLiteral("all");
    searchQuery_.clear();
    emit filtersChanged();
    applyFiltersAndSort(prevId);
}

void AuditViewModel::setSelectedRow(int row) {
    const int count = tableModel_->rowCount();
    const int clamped = (row >= 0 && row < count) ? row : -1;
    if (selectedRow_ == clamped) {
        return;
    }
    selectedRow_ = clamped;
    emit selectionChanged();
}

void AuditViewModel::clearSelection() {
    setSelectedRow(-1);
}

void AuditViewModel::sortByColumn(int column, int sortOrder) {
    const Qt::SortOrder order = (sortOrder == Qt::AscendingOrder) ? Qt::AscendingOrder : Qt::DescendingOrder;
    if (sortColumn_ == column && sortOrder_ == order) {
        return;
    }
    const int64_t prevId = selectedEntryId();
    sortColumn_ = column;
    sortOrder_ = order;
    applyFiltersAndSort(prevId);
}

void AuditViewModel::refresh() {
    if (!auditRepository_) {
        allEntries_.clear();
        applyFiltersAndSort(-1);
        setLoading(false);
        return;
    }

    setLoading(true);
    auto repo = auditRepository_;
    enqueueWorkerTask([this, repo = std::move(repo)]() {
        auto queryRes = repo->queryRecent(kDefaultQueryLimit, std::nullopt);
        if (shuttingDown_.load(std::memory_order_acquire)) {
            return;
        }

        if (!queryRes.hasValue()) {
            const QString errMsg = QString::fromUtf8(
                queryRes.error().message.data(),
                static_cast<qsizetype>(queryRes.error().message.size()));
            QMetaObject::invokeMethod(
                this,
                [this, errMsg]() {
                    setLoading(false);
                    setLastError(errMsg);
                },
                Qt::QueuedConnection);
            return;
        }

        auto entries = std::move(queryRes.value());
        QMetaObject::invokeMethod(
            this,
            [this, entries = std::move(entries)]() mutable {
                const int64_t prevId = selectedEntryId();
                allEntries_ = std::move(entries);
                setLastError(QString());
                applyFiltersAndSort(prevId);
                setLoading(false);
            },
            Qt::QueuedConnection);
    });
}

void AuditViewModel::requestRollbackSelected() {
    if (!hasSelection()) {
        return;
    }
    requestRollback(selectedEntryId());
}

void AuditViewModel::requestRollback(qint64 auditId) {
    if (rollbackBusy_ || auditId <= 0) {
        return;
    }

    const lcc::AuditEntry* entryPtr = findEntryById(auditId);
    if (!entryPtr) {
        setLastError(QStringLiteral("Audit entry #%1 was not found.").arg(auditId));
        emit rollbackFailed(auditId, lastError_);
        return;
    }

    if (!entryPtr->reversible || entryPtr->rolledBack) {
        setLastError(entryPtr->rolledBack
            ? QStringLiteral("Audit entry #%1 has already been rolled back.").arg(auditId)
            : QStringLiteral("Audit entry #%1 is not reversible.").arg(auditId));
        emit rollbackFailed(auditId, lastError_);
        return;
    }

    const lcc::AuditEntry entryCopy = *entryPtr;
    if (confirmBridge_) {
        const QString actionStr = QString::fromUtf8(entryCopy.action.data(), static_cast<qsizetype>(entryCopy.action.size()));
        const QString targetStr = QString::fromUtf8(entryCopy.target.data(), static_cast<qsizetype>(entryCopy.target.size()));

        ConfirmDialogRequest req;
        req.title = QStringLiteral("Rollback System Change");
        req.description = QStringLiteral("Restore the previous state recorded before '%1'. Live state will be verified first to detect external changes.")
            .arg(actionStr);
        req.riskLevel = entryCopy.elevated ? QStringLiteral("caution") : QStringLiteral("safe");
        req.requiresElevation = entryCopy.elevated;
        req.reversible = true;
        req.targetSummary = targetStr;
        req.diffItems = buildDiffItems(
            entryCopy.newStateJson,
            entryCopy.previousStateJson,
            targetStr.isEmpty() ? actionStr : targetStr,
            false);
        req.confirmText = QStringLiteral("Rollback");
        req.cancelText = QStringLiteral("Cancel");
        req.onResolved = [this, auditId](bool confirmed) {
            if (confirmed) {
                executeRollbackAsync(auditId, lcc::RollbackMode::VerifyFirst);
            } else {
                setFeedback(QStringLiteral("Rollback cancelled."), QStringLiteral("neutral"));
            }
        };

        if (!confirmBridge_->requestConfirmation(std::move(req))) {
            setFeedback(QStringLiteral("Another confirmation dialog is already active."), QStringLiteral("warn"));
        }
        return;
    }

    executeRollbackAsync(auditId, lcc::RollbackMode::VerifyFirst);
}

void AuditViewModel::confirmOverwriteRollback(qint64 auditId) {
    if (rollbackBusy_ || auditId <= 0) {
        return;
    }
    if (!hasPendingConflict_ || conflictEntryId_ != auditId) {
        const QString msg = QStringLiteral("No pending rollback conflict exists for entry #%1.").arg(auditId);
        setLastError(msg);
        emit rollbackFailed(auditId, msg);
        return;
    }
    executeRollbackAsync(auditId, lcc::RollbackMode::OverwriteConfirmed);
}

void AuditViewModel::dismissConflict() {
    if (!hasPendingConflict_) {
        return;
    }
    hasPendingConflict_ = false;
    conflictEntryId_ = 0;
    conflictMessage_.clear();
    emit rollbackStateChanged();
    setFeedback(QStringLiteral("Rollback cancelled to preserve external changes."), QStringLiteral("neutral"));
}

void AuditViewModel::executeRollbackAsync(int64_t auditId, lcc::RollbackMode mode) {
    if (!rollbackEngine_) {
        const QString msg = QStringLiteral("Rollback engine is unavailable.");
        setLastError(msg);
        emit rollbackFailed(auditId, msg);
        return;
    }

    setRollbackBusy(true);
    setLastError(QString());

    auto engine = rollbackEngine_;
    enqueueWorkerTask([this, engine = std::move(engine), auditId, mode]() {
        const auto res = engine->rollback(auditId, mode);
        if (shuttingDown_.load(std::memory_order_acquire)) {
            return;
        }

        if (res.hasValue()) {
            QMetaObject::invokeMethod(
                this,
                [this, auditId]() {
                    hasPendingConflict_ = false;
                    conflictEntryId_ = 0;
                    conflictMessage_.clear();
                    for (auto& e : allEntries_) {
                        if (e.id == auditId) {
                            e.rolledBack = true;
                            break;
                        }
                    }
                    setRollbackBusy(false);
                    applyFiltersAndSort(auditId);
                    setFeedback(
                        QStringLiteral("Audit entry #%1 was rolled back successfully.").arg(auditId),
                        QStringLiteral("ok"));
                    emit rollbackSucceeded(auditId);
                    refresh();
                },
                Qt::QueuedConnection);
            return;
        }

        const lcc::Error err = res.error();
        const QString errMsg = QString::fromUtf8(err.message.data(), static_cast<qsizetype>(err.message.size()));
        QMetaObject::invokeMethod(
            this,
            [this, auditId, code = err.code, errMsg]() {
                setRollbackBusy(false);

                if (code == lcc::ErrorCode::RollbackConflict) {
                    hasPendingConflict_ = true;
                    conflictEntryId_ = auditId;
                    conflictMessage_ = errMsg.isEmpty()
                        ? QStringLiteral("Target state was modified outside Legion Control Center since this change was applied.")
                        : errMsg;
                    emit rollbackStateChanged();
                    setFeedback(conflictMessage_, QStringLiteral("warn"));
                    emit rollbackConflictDetected(auditId, conflictMessage_);

                    if (confirmBridge_) {
                        if (const lcc::AuditEntry* entryPtr = findEntryById(auditId)) {
                            promptOverwriteConfirmation(*entryPtr, conflictMessage_);
                        }
                    }
                    return;
                }

                if (hasPendingConflict_ && conflictEntryId_ == auditId) {
                    hasPendingConflict_ = false;
                    conflictEntryId_ = 0;
                    conflictMessage_.clear();
                    emit rollbackStateChanged();
                }

                setLastError(errMsg);
                setFeedback(errMsg, QStringLiteral("danger"));
                emit rollbackFailed(auditId, errMsg);
            },
            Qt::QueuedConnection);
    });
}

void AuditViewModel::promptOverwriteConfirmation(const lcc::AuditEntry& entry, const QString& conflictDetail) {
    if (!confirmBridge_) {
        return;
    }

    const qint64 auditId = static_cast<qint64>(entry.id);
    const QString actionStr = QString::fromUtf8(entry.action.data(), static_cast<qsizetype>(entry.action.size()));
    const QString targetStr = QString::fromUtf8(entry.target.data(), static_cast<qsizetype>(entry.target.size()));

    ConfirmDialogRequest req;
    req.title = QStringLiteral("External Change Detected — Overwrite?");
    req.description = QStringLiteral("%1 Proceeding will force-restore the recorded previous state and overwrite external modifications.")
        .arg(conflictDetail);
    req.riskLevel = QStringLiteral("destructive");
    req.requiresElevation = entry.elevated;
    req.reversible = false;
    req.requireIrreversibleAck = true;
    req.irreversibleAckText = QStringLiteral("I understand this will overwrite changes made outside Legion Control Center.");
    req.targetSummary = targetStr;
    req.diffItems = buildDiffItems(
        entry.newStateJson,
        entry.previousStateJson,
        targetStr.isEmpty() ? actionStr : targetStr,
        true);
    req.confirmText = QStringLiteral("Overwrite & Rollback");
    req.cancelText = QStringLiteral("Cancel");
    req.onResolved = [this, auditId](bool confirmed) {
        if (confirmed) {
            confirmOverwriteRollback(auditId);
        } else {
            dismissConflict();
        }
    };

    (void)confirmBridge_->requestConfirmation(std::move(req));
}

void AuditViewModel::applyFiltersAndSort(int64_t preserveSelectedId) {
    const QString queryLower = searchQuery_.trimmed().toLower();

    std::vector<lcc::AuditEntry> filtered;
    filtered.reserve(allEntries_.size());

    for (const auto& entry : allEntries_) {
        if (moduleFilter_ != QStringLiteral("all")) {
            const QString mod = QString::fromUtf8(entry.module.data(), static_cast<qsizetype>(entry.module.size())).toLower();
            if (mod != moduleFilter_) {
                continue;
            }
        }

        if (statusFilter_ != QStringLiteral("all")) {
            if (AuditTableModel::statusKey(entry.resultStatus) != statusFilter_) {
                continue;
            }
        }

        if (!queryLower.isEmpty()) {
            const QString mod = QString::fromUtf8(entry.module.data(), static_cast<qsizetype>(entry.module.size())).toLower();
            const QString act = QString::fromUtf8(entry.action.data(), static_cast<qsizetype>(entry.action.size())).toLower();
            const QString tgt = QString::fromUtf8(entry.target.data(), static_cast<qsizetype>(entry.target.size())).toLower();
            const QString err = QString::fromUtf8(entry.errorMessage.data(), static_cast<qsizetype>(entry.errorMessage.size())).toLower();
            if (!mod.contains(queryLower)
                && !act.contains(queryLower)
                && !tgt.contains(queryLower)
                && !err.contains(queryLower)) {
                continue;
            }
        }

        filtered.push_back(entry);
    }

    const bool asc = (sortOrder_ == Qt::AscendingOrder);
    std::stable_sort(filtered.begin(), filtered.end(), [this, asc](const lcc::AuditEntry& a, const lcc::AuditEntry& b) {
        int cmp = 0;
        switch (sortColumn_) {
            case AuditTableModel::TimeColumn:
                cmp = (a.timestampUtcMs < b.timestampUtcMs) ? -1 : ((a.timestampUtcMs > b.timestampUtcMs) ? 1 : 0);
                if (cmp == 0) {
                    cmp = (a.id < b.id) ? -1 : ((a.id > b.id) ? 1 : 0);
                }
                break;
            case AuditTableModel::ModuleColumn:
                cmp = a.module.compare(b.module);
                break;
            case AuditTableModel::ActionColumn:
                cmp = a.action.compare(b.action);
                break;
            case AuditTableModel::TargetColumn:
                cmp = a.target.compare(b.target);
                break;
            case AuditTableModel::StatusColumn:
                cmp = (static_cast<int>(a.resultStatus) < static_cast<int>(b.resultStatus))
                    ? -1
                    : ((static_cast<int>(a.resultStatus) > static_cast<int>(b.resultStatus)) ? 1 : 0);
                break;
            case AuditTableModel::RollbackColumn: {
                const int rankA = a.rolledBack ? 2 : (a.reversible ? 1 : 0);
                const int rankB = b.rolledBack ? 2 : (b.reversible ? 1 : 0);
                cmp = (rankA < rankB) ? -1 : ((rankA > rankB) ? 1 : 0);
                break;
            }
            default:
                cmp = (a.id < b.id) ? -1 : ((a.id > b.id) ? 1 : 0);
                break;
        }
        return asc ? (cmp < 0) : (cmp > 0);
    });

    tableModel_->setEntries(std::move(filtered));

    int nextSelectedRow = -1;
    if (preserveSelectedId > 0) {
        const auto& rows = tableModel_->entries();
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].id == preserveSelectedId) {
                nextSelectedRow = static_cast<int>(i);
                break;
            }
        }
    }

    selectedRow_ = nextSelectedRow;
    emit entriesChanged();
    emit selectionChanged();
}

const lcc::AuditEntry* AuditViewModel::findEntryById(int64_t auditId) const noexcept {
    for (const auto& entry : allEntries_) {
        if (entry.id == auditId) {
            return &entry;
        }
    }
    return nullptr;
}

void AuditViewModel::setLoading(bool loading) {
    if (loading_ == loading) {
        return;
    }
    loading_ = loading;
    emit loadingChanged();
}

void AuditViewModel::setRollbackBusy(bool busy) {
    if (rollbackBusy_ == busy) {
        return;
    }
    rollbackBusy_ = busy;
    emit rollbackStateChanged();
    emit selectionChanged();
}

void AuditViewModel::setLastError(const QString& error) {
    if (lastError_ == error) {
        return;
    }
    lastError_ = error;
    emit lastErrorChanged();
}

void AuditViewModel::setFeedback(const QString& message, const QString& variant) {
    if (lastFeedback_ == message && lastFeedbackVariant_ == variant) {
        return;
    }
    lastFeedback_ = message;
    lastFeedbackVariant_ = variant;
    emit lastFeedbackChanged();
}

QString AuditViewModel::prettyPrintJson(const std::string& rawJson) {
    if (rawJson.empty()) {
        return QStringLiteral("{}");
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(rawJson), &err);
    if (err.error == QJsonParseError::NoError && !doc.isNull()) {
        return QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).trimmed();
    }
    return QString::fromUtf8(rawJson.data(), static_cast<qsizetype>(rawJson.size())).trimmed();
}

QVariantList AuditViewModel::buildDiffItems(
    const std::string& fromJson,
    const std::string& toJson,
    const QString& fallbackTarget,
    bool markSourceModifiedExternally) {
    QVariantList items;

    QJsonParseError fromErr{};
    QJsonParseError toErr{};
    const QJsonDocument fromDoc = fromJson.empty()
        ? QJsonDocument()
        : QJsonDocument::fromJson(QByteArray::fromStdString(fromJson), &fromErr);
    const QJsonDocument toDoc = toJson.empty()
        ? QJsonDocument()
        : QJsonDocument::fromJson(QByteArray::fromStdString(toJson), &toErr);

    const bool fromObjValid = !fromDoc.isNull() && fromErr.error == QJsonParseError::NoError && fromDoc.isObject();
    const bool toObjValid = !toDoc.isNull() && toErr.error == QJsonParseError::NoError && toDoc.isObject();

    if (fromObjValid || toObjValid) {
        const QJsonObject fromObj = fromObjValid ? fromDoc.object() : QJsonObject{};
        const QJsonObject toObj = toObjValid ? toDoc.object() : QJsonObject{};

        QStringList keys = fromObj.keys();
        for (const QString& k : toObj.keys()) {
            if (!fromObj.contains(k)) {
                keys.append(k);
            }
        }
        std::sort(keys.begin(), keys.end());

        for (const QString& key : keys) {
            const QJsonValue oldV = fromObj.contains(key) ? fromObj.value(key) : QJsonValue::Undefined;
            const QJsonValue newV = toObj.contains(key) ? toObj.value(key) : QJsonValue::Undefined;
            if (oldV != newV || markSourceModifiedExternally) {
                QString oldFormatted = formatJsonValue(oldV);
                if (markSourceModifiedExternally) {
                    oldFormatted = QStringLiteral("%1 (modified externally)").arg(oldFormatted);
                }
                QVariantMap row;
                row.insert(QStringLiteral("target"), key);
                row.insert(QStringLiteral("oldValue"), oldFormatted);
                row.insert(QStringLiteral("newValue"), formatJsonValue(newV));
                items.append(row);
            }
        }
    }

    if (items.isEmpty() && (!fromJson.empty() || !toJson.empty())) {
        QString oldText = compactOrRawJson(fromJson);
        if (markSourceModifiedExternally) {
            oldText = oldText.isEmpty()
                ? QStringLiteral("Current live state (modified externally)")
                : QStringLiteral("%1 (modified externally)").arg(oldText);
        }
        QVariantMap row;
        row.insert(QStringLiteral("target"), fallbackTarget.isEmpty() ? QStringLiteral("State") : fallbackTarget);
        row.insert(QStringLiteral("oldValue"), oldText);
        row.insert(QStringLiteral("newValue"), compactOrRawJson(toJson));
        items.append(row);
    }

    return items;
}

} // namespace lcc::app
