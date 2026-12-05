#pragma once

#include "ConfirmDialogBridge.hpp"
#include "ProcessSnapshotService.hpp"
#include "ProcessSortFilterProxyModel.hpp"
#include "ProcessTableModel.hpp"

#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

namespace lcc::app {

/// Layer 2 ViewModel for ProcessesPage.qml & ProcessInspectorDrawer.qml.
/// Polls ProcessSnapshotService off the UI thread at 1 Hz, updates ProcessTableModel
/// differentially without resetting scroll or selection, and routes Terminate / Priority
/// actions through ConfirmDialogBridge (Realtime priority is strictly excluded).
class ProcessViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QObject* model READ proxyModel CONSTANT)
    Q_PROPERTY(int totalProcessCount READ totalProcessCount NOTIFY snapshotUpdated)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString lastStatusMessage READ lastStatusMessage NOTIFY actionMessageChanged)
    Q_PROPERTY(bool lastStatusIsError READ lastStatusIsError NOTIFY actionMessageChanged)

    // Selected process inspector state (preserved across 1 Hz updates by PID + CreationTime)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(uint selectedPid READ selectedPid NOTIFY selectionChanged)
    Q_PROPERTY(qulonglong selectedCreationTime READ selectedCreationTime NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCreationTimeKey READ selectedCreationTimeKey NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedName READ selectedName NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedPath READ selectedPath NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedPublisher READ selectedPublisher NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedSignatureText READ selectedSignatureText NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCpuText READ selectedCpuText NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedMemoryText READ selectedMemoryText NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedDiskText READ selectedDiskText NOTIFY selectionChanged)
    Q_PROPERTY(int selectedPriority READ selectedPriority NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedPriorityText READ selectedPriorityText NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedElevated READ selectedElevated NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedProtected READ selectedProtected NOTIFY selectionChanged)

public:
    explicit ProcessViewModel(
        std::shared_ptr<processes::ProcessSnapshotService> service,
        ConfirmDialogBridge* confirmDialog = nullptr,
        int pollIntervalMs = 1000,
        QObject* parent = nullptr);

    ~ProcessViewModel() override;

    ProcessViewModel(const ProcessViewModel&) = delete;
    ProcessViewModel& operator=(const ProcessViewModel&) = delete;

    void startPolling();
    void stopPolling();
    void shutdown();

    Q_INVOKABLE void refreshNow();
    void refreshSync();

    Q_INVOKABLE void selectProcess(uint pid, qulonglong creationTime);
    /// Lossless 64-bit FILETIME selection for QML (avoids JS Number 53-bit precision loss).
    Q_INVOKABLE void selectProcessByKey(uint pid, const QString& creationTimeKey);
    Q_INVOKABLE void clearSelection();

    /// Prompts via ConfirmDialogBridge (when attached) and terminates selected process.
    Q_INVOKABLE void requestTerminateSelected(bool gracefulFirst = true);

    /// Prompts via ConfirmDialogBridge (when attached) and updates priority (0..4 only; no Realtime).
    Q_INVOKABLE void requestSetPrioritySelected(int priorityValue);

    [[nodiscard]] ProcessTableModel* sourceModel() noexcept { return &sourceModel_; }
    [[nodiscard]] ProcessSortFilterProxyModel* proxyModel() noexcept { return &proxyModel_; }
    [[nodiscard]] int totalProcessCount() const noexcept { return sourceModel_.rowCount(); }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] QString lastStatusMessage() const { return lastStatusMessage_; }
    [[nodiscard]] bool lastStatusIsError() const noexcept { return lastStatusIsError_; }

    [[nodiscard]] bool hasSelection() const noexcept { return hasSelection_; }
    [[nodiscard]] uint selectedPid() const noexcept { return selectedPid_; }
    [[nodiscard]] qulonglong selectedCreationTime() const noexcept { return selectedCreationTime_; }
    [[nodiscard]] QString selectedCreationTimeKey() const { return QString::number(selectedCreationTime_); }
    [[nodiscard]] QString selectedName() const { return selectedName_; }
    [[nodiscard]] QString selectedPath() const { return selectedPath_; }
    [[nodiscard]] QString selectedPublisher() const { return selectedPublisher_; }
    [[nodiscard]] QString selectedSignatureText() const { return selectedSignatureText_; }
    [[nodiscard]] QString selectedCpuText() const { return selectedCpuText_; }
    [[nodiscard]] QString selectedMemoryText() const { return selectedMemoryText_; }
    [[nodiscard]] QString selectedDiskText() const { return selectedDiskText_; }
    [[nodiscard]] int selectedPriority() const noexcept { return selectedPriority_; }
    [[nodiscard]] QString selectedPriorityText() const { return selectedPriorityText_; }
    [[nodiscard]] bool selectedElevated() const noexcept { return selectedElevated_; }
    [[nodiscard]] bool selectedProtected() const noexcept { return selectedProtected_; }

signals:
    void snapshotUpdated();
    void selectionChanged();
    void busyChanged();
    void actionMessageChanged();

private:
    void executeTerminate(uint32_t pid, uint64_t creationTime, bool gracefulFirst);
    void executeSetPriority(uint32_t pid, uint64_t creationTime, ProcessPriority priority);
    void syncInspectorFromSelection();
    void setStatusMessage(QString msg, bool isError);
    void joinWorker();

    std::shared_ptr<processes::ProcessSnapshotService> service_;
    ConfirmDialogBridge* confirmDialog_{nullptr};

    ProcessTableModel sourceModel_;
    ProcessSortFilterProxyModel proxyModel_;
    QTimer pollTimer_;
    int pollIntervalMs_{1000};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::atomic<bool> snapshotInFlight_{false};
    std::thread worker_;
    bool shutDown_{false};
    bool busy_{false};

    bool hasSelection_{false};
    uint32_t selectedPid_{0};
    uint64_t selectedCreationTime_{0};
    QString selectedName_;
    QString selectedPath_;
    QString selectedPublisher_;
    QString selectedSignatureText_;
    QString selectedCpuText_;
    QString selectedMemoryText_;
    QString selectedDiskText_;
    int selectedPriority_{static_cast<int>(ProcessPriority::Normal)};
    QString selectedPriorityText_{QStringLiteral("Normal")};
    bool selectedElevated_{false};
    bool selectedProtected_{false};

    QString lastStatusMessage_;
    bool lastStatusIsError_{false};
};

} // namespace lcc::app
