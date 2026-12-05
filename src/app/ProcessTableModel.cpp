#include "ProcessTableModel.hpp"

#include <cmath>
#include <unordered_map>
#include <utility>

namespace lcc::app {

namespace {

struct ProcessKey {
    uint32_t pid{0};
    uint64_t creationTime{0};
    bool operator==(const ProcessKey& o) const noexcept {
        return pid == o.pid && creationTime == o.creationTime;
    }
};

struct ProcessKeyHash {
    size_t operator()(const ProcessKey& k) const noexcept {
        return std::hash<uint64_t>{}(k.creationTime ^ (static_cast<uint64_t>(k.pid) << 32u));
    }
};

} // namespace

ProcessTableModel::ProcessTableModel(QObject* parent)
    : QAbstractListModel(parent) {}

int ProcessTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

QVariant ProcessTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }
    const ProcessInfo& p = rows_[static_cast<size_t>(index.row())];
    switch (role) {
        case PidRole: return static_cast<uint>(p.pid);
        case ParentPidRole: return static_cast<uint>(p.parentPid);
        case SessionIdRole: return static_cast<uint>(p.sessionId);
        case CreationTimeRole: return static_cast<qulonglong>(p.creationTimeFileTime);
        case CreationTimeKeyRole: return QString::number(p.creationTimeFileTime);
        case NameRole: return QString::fromUtf8(p.name);
        case ExecutablePathRole: return QString::fromUtf8(p.executablePath);
        case PublisherRole: return p.publisher.empty() ? QStringLiteral("Unknown") : QString::fromUtf8(p.publisher);
        case CpuPercentRole: return p.cpuPercent;
        case CpuTextRole: return QString::number(p.cpuPercent, 'f', 1) + QStringLiteral("%");
        case MemoryBytesRole: return static_cast<qulonglong>(p.privateWorkingSetBytes);
        case MemoryTextRole: return formatMemoryMb(p.privateWorkingSetBytes);
        case DiskIoBytesRole: return static_cast<qulonglong>(p.diskReadBytesPerSec + p.diskWriteBytesPerSec);
        case DiskIoTextRole: return formatDiskIo(p.diskReadBytesPerSec + p.diskWriteBytesPerSec);
        case PriorityRole: return static_cast<int>(p.priority);
        case PriorityTextRole: return priorityToText(p.priority);
        case SignatureRole: return static_cast<int>(p.signature);
        case SignatureTextRole: return signatureToText(p.signature);
        case ElevatedRole: return p.elevated;
        case ProtectedCriticalRole: return p.isProtectedCritical;
        case OwnedByCurrentUserRole: return p.ownedByCurrentUser;
        default: return {};
    }
}

QHash<int, QByteArray> ProcessTableModel::roleNames() const {
    return {
        {PidRole, "pid"},
        {ParentPidRole, "parentPid"},
        {SessionIdRole, "sessionId"},
        {CreationTimeRole, "creationTime"},
        {CreationTimeKeyRole, "creationTimeKey"},
        {NameRole, "name"},
        {ExecutablePathRole, "executablePath"},
        {PublisherRole, "publisher"},
        {CpuPercentRole, "cpuPercent"},
        {CpuTextRole, "cpuText"},
        {MemoryBytesRole, "memoryBytes"},
        {MemoryTextRole, "memoryText"},
        {DiskIoBytesRole, "diskIoBytes"},
        {DiskIoTextRole, "diskIoText"},
        {PriorityRole, "priority"},
        {PriorityTextRole, "priorityText"},
        {SignatureRole, "signature"},
        {SignatureTextRole, "signatureText"},
        {ElevatedRole, "elevated"},
        {ProtectedCriticalRole, "protectedCritical"},
        {OwnedByCurrentUserRole, "ownedByCurrentUser"},
    };
}

void ProcessTableModel::applySnapshot(std::vector<ProcessInfo> nextProcesses) {
    std::unordered_map<ProcessKey, size_t, ProcessKeyHash> nextMap;
    nextMap.reserve(nextProcesses.size());
    for (size_t i = 0; i < nextProcesses.size(); ++i) {
        nextMap.emplace(ProcessKey{nextProcesses[i].pid, nextProcesses[i].creationTimeFileTime}, i);
    }

    // 1. Remove exited processes (back-to-front to keep indices valid)
    for (int i = static_cast<int>(rows_.size()) - 1; i >= 0; --i) {
        const ProcessKey key{rows_[static_cast<size_t>(i)].pid, rows_[static_cast<size_t>(i)].creationTimeFileTime};
        if (!nextMap.contains(key)) {
            beginRemoveRows(QModelIndex(), i, i);
            rows_.erase(rows_.begin() + i);
            endRemoveRows();
        }
    }

    // 2. Update surviving rows in-place with dataChanged
    std::unordered_map<ProcessKey, size_t, ProcessKeyHash> existingMap;
    existingMap.reserve(rows_.size());
    for (size_t i = 0; i < rows_.size(); ++i) {
        const ProcessKey key{rows_[i].pid, rows_[i].creationTimeFileTime};
        existingMap.emplace(key, i);

        const auto nextIt = nextMap.find(key);
        if (nextIt == nextMap.end()) {
            continue;
        }
        const ProcessInfo& next = nextProcesses[nextIt->second];
        ProcessInfo& cur = rows_[i];

        QList<int> changed;
        if (std::abs(cur.cpuPercent - next.cpuPercent) > 0.05) {
            cur.cpuPercent = next.cpuPercent;
            changed << CpuPercentRole << CpuTextRole;
        }
        if (cur.privateWorkingSetBytes != next.privateWorkingSetBytes) {
            cur.privateWorkingSetBytes = next.privateWorkingSetBytes;
            changed << MemoryBytesRole << MemoryTextRole;
        }
        if (cur.diskReadBytesPerSec != next.diskReadBytesPerSec
            || cur.diskWriteBytesPerSec != next.diskWriteBytesPerSec) {
            cur.diskReadBytesPerSec = next.diskReadBytesPerSec;
            cur.diskWriteBytesPerSec = next.diskWriteBytesPerSec;
            changed << DiskIoBytesRole << DiskIoTextRole;
        }
        if (cur.priority != next.priority) {
            cur.priority = next.priority;
            changed << PriorityRole << PriorityTextRole;
        }
        if (cur.signature != next.signature) {
            cur.signature = next.signature;
            changed << SignatureRole << SignatureTextRole;
        }
        if (cur.publisher != next.publisher) {
            cur.publisher = next.publisher;
            changed << PublisherRole;
        }
        if (cur.elevated != next.elevated) {
            cur.elevated = next.elevated;
            changed << ElevatedRole;
        }
        if (cur.isProtectedCritical != next.isProtectedCritical) {
            cur.isProtectedCritical = next.isProtectedCritical;
            changed << ProtectedCriticalRole;
        }

        if (!changed.isEmpty()) {
            const QModelIndex idx = index(static_cast<int>(i), 0);
            emit dataChanged(idx, idx, changed);
        }
    }

    // 3. Append newly spawned processes
    std::vector<ProcessInfo> toAppend;
    for (auto& p : nextProcesses) {
        const ProcessKey key{p.pid, p.creationTimeFileTime};
        if (!existingMap.contains(key)) {
            toAppend.push_back(std::move(p));
        }
    }
    if (!toAppend.empty()) {
        const int first = static_cast<int>(rows_.size());
        const int last = first + static_cast<int>(toAppend.size()) - 1;
        beginInsertRows(QModelIndex(), first, last);
        for (auto& p : toAppend) {
            rows_.push_back(std::move(p));
        }
        endInsertRows();
    }
}

const ProcessInfo* ProcessTableModel::findByIdentity(uint32_t pid, uint64_t creationTime) const noexcept {
    for (const auto& p : rows_) {
        if (p.pid == pid && p.creationTimeFileTime == creationTime) {
            return &p;
        }
    }
    return nullptr;
}

int ProcessTableModel::rowForIdentity(uint32_t pid, uint64_t creationTime) const noexcept {
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].pid == pid && rows_[i].creationTimeFileTime == creationTime) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

QString ProcessTableModel::priorityToText(ProcessPriority p) {
    switch (p) {
        case ProcessPriority::Idle: return QStringLiteral("Idle");
        case ProcessPriority::BelowNormal: return QStringLiteral("Below Normal");
        case ProcessPriority::AboveNormal: return QStringLiteral("Above Normal");
        case ProcessPriority::High: return QStringLiteral("High");
        case ProcessPriority::Normal:
        default: return QStringLiteral("Normal");
    }
}

QString ProcessTableModel::signatureToText(SignatureStatus s) {
    switch (s) {
        case SignatureStatus::ValidTrusted: return QStringLiteral("Trusted");
        case SignatureStatus::Unsigned: return QStringLiteral("Unsigned");
        case SignatureStatus::InvalidOrUntrusted: return QStringLiteral("Untrusted");
        case SignatureStatus::VerificationError: return QStringLiteral("Verify Error");
        case SignatureStatus::Unknown:
        default: return QStringLiteral("Checking");
    }
}

QString ProcessTableModel::formatMemoryMb(uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    return QString::number(mb, 'f', 1) + QStringLiteral(" MB");
}

QString ProcessTableModel::formatDiskIo(uint64_t bytesPerSec) {
    if (bytesPerSec == 0) {
        return QStringLiteral("0.0 MB/s");
    }
    const double mbs = static_cast<double>(bytesPerSec) / (1024.0 * 1024.0);
    return QString::number(mbs, 'f', 2) + QStringLiteral(" MB/s");
}

} // namespace lcc::app
