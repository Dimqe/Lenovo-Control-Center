#pragma once

#include "ConfirmDialogBridge.hpp"

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <QAbstractTableModel>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace lcc::app {

/// Virtualized QAbstractTableModel backing AuditPage's LccDataTable.
class AuditTableModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column : int {
        TimeColumn = 0,
        ModuleColumn = 1,
        ActionColumn = 2,
        TargetColumn = 3,
        StatusColumn = 4,
        RollbackColumn = 5,
        ColumnCount = 6
    };

    explicit AuditTableModel(QObject* parent = nullptr);

    void setEntries(std::vector<lcc::AuditEntry> entries);
    [[nodiscard]] const std::vector<lcc::AuditEntry>& entries() const noexcept { return entries_; }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    [[nodiscard]] static QString formatTimestampUtc(int64_t timestampUtcMs);
    [[nodiscard]] static QString statusKey(lcc::AuditResult status);
    [[nodiscard]] static QString statusLabel(lcc::AuditResult status);
    [[nodiscard]] static QString statusVariant(lcc::AuditResult status);
    [[nodiscard]] static QString rollbackStateLabel(const lcc::AuditEntry& entry);

private:
    std::vector<lcc::AuditEntry> entries_;
};

/// UI ViewModel for AuditPage.qml (TASKS.md LCC-008).
///
/// Threading & security guarantees:
/// - Never performs blocking IAuditRepository or RollbackEngine I/O on the UI thread;
///   all repository queries and rollback calls execute on a dedicated background worker
///   thread and marshal state updates back to the UI thread via Qt::QueuedConnection.
/// - RollbackMode::OverwriteConfirmed is only invoked after a prior RollbackConflict
///   and explicit user overwrite confirmation (via ConfirmDialogBridge or explicit
///   confirmOverwriteRollback()).
class AuditViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QAbstractTableModel* tableModel READ tableModel CONSTANT)
    Q_PROPERTY(QString moduleFilter READ moduleFilter WRITE setModuleFilter NOTIFY filtersChanged)
    Q_PROPERTY(QString statusFilter READ statusFilter WRITE setStatusFilter NOTIFY filtersChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filtersChanged)
    Q_PROPERTY(QVariantList availableModules READ availableModules NOTIFY entriesChanged)
    Q_PROPERTY(QVariantList availableStatuses READ availableStatuses CONSTANT)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY entriesChanged)
    Q_PROPERTY(int filteredCount READ filteredCount NOTIFY entriesChanged)
    Q_PROPERTY(int selectedRow READ selectedRow WRITE setSelectedRow NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(qint64 selectedEntryId READ selectedEntryId NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedEntry READ selectedEntry NOTIFY selectionChanged)
    Q_PROPERTY(bool canRollbackSelected READ canRollbackSelected NOTIFY selectionChanged)
    Q_PROPERTY(bool loading READ isLoading NOTIFY loadingChanged)
    Q_PROPERTY(bool rollbackBusy READ isRollbackBusy NOTIFY rollbackStateChanged)
    Q_PROPERTY(bool hasPendingConflict READ hasPendingConflict NOTIFY rollbackStateChanged)
    Q_PROPERTY(qint64 conflictEntryId READ conflictEntryId NOTIFY rollbackStateChanged)
    Q_PROPERTY(QString conflictMessage READ conflictMessage NOTIFY rollbackStateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString lastFeedback READ lastFeedback NOTIFY lastFeedbackChanged)
    Q_PROPERTY(QString lastFeedbackVariant READ lastFeedbackVariant NOTIFY lastFeedbackChanged)

public:
    static constexpr size_t kDefaultQueryLimit = 500;

    explicit AuditViewModel(
        std::shared_ptr<lcc::IAuditRepository> auditRepository,
        std::shared_ptr<lcc::RollbackEngine> rollbackEngine,
        std::shared_ptr<lcc::EventBus> eventBus = nullptr,
        ConfirmDialogBridge* confirmBridge = nullptr,
        QObject* parent = nullptr);

    ~AuditViewModel() override;

    [[nodiscard]] QAbstractTableModel* tableModel() const noexcept { return tableModel_; }
    [[nodiscard]] QString moduleFilter() const { return moduleFilter_; }
    [[nodiscard]] QString statusFilter() const { return statusFilter_; }
    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    [[nodiscard]] QVariantList availableModules() const;
    [[nodiscard]] QVariantList availableStatuses() const;
    [[nodiscard]] int totalCount() const noexcept { return static_cast<int>(allEntries_.size()); }
    [[nodiscard]] int filteredCount() const noexcept { return tableModel_->rowCount(); }
    [[nodiscard]] int selectedRow() const noexcept { return selectedRow_; }
    [[nodiscard]] bool hasSelection() const noexcept;
    [[nodiscard]] qint64 selectedEntryId() const noexcept;
    [[nodiscard]] QVariantMap selectedEntry() const;
    [[nodiscard]] bool canRollbackSelected() const noexcept;
    [[nodiscard]] bool isLoading() const noexcept { return loading_; }
    [[nodiscard]] bool isRollbackBusy() const noexcept { return rollbackBusy_; }
    [[nodiscard]] bool hasPendingConflict() const noexcept { return hasPendingConflict_; }
    [[nodiscard]] qint64 conflictEntryId() const noexcept { return conflictEntryId_; }
    [[nodiscard]] QString conflictMessage() const { return conflictMessage_; }
    [[nodiscard]] QString lastError() const { return lastError_; }
    [[nodiscard]] QString lastFeedback() const { return lastFeedback_; }
    [[nodiscard]] QString lastFeedbackVariant() const { return lastFeedbackVariant_; }

    void setConfirmDialogBridge(ConfirmDialogBridge* bridge);

    Q_INVOKABLE void setModuleFilter(const QString& module);
    Q_INVOKABLE void setStatusFilter(const QString& status);
    Q_INVOKABLE void setSearchQuery(const QString& query);
    Q_INVOKABLE void clearFilters();
    Q_INVOKABLE void setSelectedRow(int row);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void sortByColumn(int column, int sortOrder);
    Q_INVOKABLE void refresh();

    /// Initiates rollback for the currently selected audit entry.
    /// Presents confirmation via ConfirmDialogBridge when attached.
    Q_INVOKABLE void requestRollbackSelected();

    /// Initiates rollback for a specific auditId.
    Q_INVOKABLE void requestRollback(qint64 auditId);

    /// Explicitly confirms overwriting external state after a RollbackConflict.
    Q_INVOKABLE void confirmOverwriteRollback(qint64 auditId);

    /// Dismisses a pending RollbackConflict state without overwriting.
    Q_INVOKABLE void dismissConflict();

    [[nodiscard]] static QString prettyPrintJson(const std::string& rawJson);
    [[nodiscard]] static QVariantList buildDiffItems(
        const std::string& fromJson,
        const std::string& toJson,
        const QString& fallbackTarget,
        bool markSourceModifiedExternally = false);

signals:
    void filtersChanged();
    void entriesChanged();
    void selectionChanged();
    void loadingChanged();
    void rollbackStateChanged();
    void lastErrorChanged();
    void lastFeedbackChanged();
    void rollbackSucceeded(qint64 auditId);
    void rollbackConflictDetected(qint64 auditId, const QString& message);
    void rollbackFailed(qint64 auditId, const QString& message);

private:
    void startWorker();
    void stopWorker();
    void enqueueWorkerTask(std::function<void()> task);

    void applyFiltersAndSort(int64_t preserveSelectedId = -1);
    const lcc::AuditEntry* findEntryById(int64_t auditId) const noexcept;
    void executeRollbackAsync(int64_t auditId, lcc::RollbackMode mode);
    void promptOverwriteConfirmation(const lcc::AuditEntry& entry, const QString& conflictDetail);
    void setLoading(bool loading);
    void setRollbackBusy(bool busy);
    void setLastError(const QString& error);
    void setFeedback(const QString& message, const QString& variant);

    std::shared_ptr<lcc::IAuditRepository> auditRepository_;
    std::shared_ptr<lcc::RollbackEngine> rollbackEngine_;
    std::shared_ptr<lcc::EventBus> eventBus_;
    lcc::SubscriptionHandle auditChangedSub_;
    QPointer<ConfirmDialogBridge> confirmBridge_;

    AuditTableModel* tableModel_{nullptr};
    std::vector<lcc::AuditEntry> allEntries_;

    QString moduleFilter_{QStringLiteral("all")};
    QString statusFilter_{QStringLiteral("all")};
    QString searchQuery_;
    int sortColumn_{AuditTableModel::TimeColumn};
    Qt::SortOrder sortOrder_{Qt::DescendingOrder};
    int selectedRow_{-1};

    bool loading_{false};
    bool rollbackBusy_{false};
    bool hasPendingConflict_{false};
    qint64 conflictEntryId_{0};
    QString conflictMessage_;
    QString lastError_;
    QString lastFeedback_;
    QString lastFeedbackVariant_{QStringLiteral("info")};

    std::mutex queueMutex_;
    std::condition_variable_any queueCv_;
    std::deque<std::function<void()>> taskQueue_;
    std::atomic<bool> shuttingDown_{false};
    std::jthread workerThread_;
};

} // namespace lcc::app
