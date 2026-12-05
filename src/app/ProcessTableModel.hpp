#pragma once

#include "lcc/contracts/ProcessTypes.hpp"

#include <QAbstractListModel>
#include <QHash>
#include <QString>

#include <cstdint>
#include <vector>

namespace lcc::app {

/// Virtualized process list model supporting differential in-place updates
/// keyed by (pid, creationTimeFileTime) without resetting scroll or selection.
class ProcessTableModel final : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles {
        PidRole = Qt::UserRole + 1,
        ParentPidRole,
        SessionIdRole,
        CreationTimeRole,
        CreationTimeKeyRole,
        NameRole,
        ExecutablePathRole,
        PublisherRole,
        CpuPercentRole,
        CpuTextRole,
        MemoryBytesRole,
        MemoryTextRole,
        DiskIoBytesRole,
        DiskIoTextRole,
        PriorityRole,
        PriorityTextRole,
        SignatureRole,
        SignatureTextRole,
        ElevatedRole,
        ProtectedCriticalRole,
        OwnedByCurrentUserRole
    };

    explicit ProcessTableModel(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// Applies a new snapshot differentially (insert/remove/dataChanged only; never modelReset).
    void applySnapshot(std::vector<ProcessInfo> nextProcesses);

    [[nodiscard]] const ProcessInfo* findByIdentity(uint32_t pid, uint64_t creationTime) const noexcept;
    [[nodiscard]] int rowForIdentity(uint32_t pid, uint64_t creationTime) const noexcept;

    [[nodiscard]] static QString priorityToText(ProcessPriority p);
    [[nodiscard]] static QString signatureToText(SignatureStatus s);
    [[nodiscard]] static QString formatMemoryMb(uint64_t bytes);
    [[nodiscard]] static QString formatDiskIo(uint64_t bytesPerSec);

private:
    std::vector<ProcessInfo> rows_;
};

} // namespace lcc::app
