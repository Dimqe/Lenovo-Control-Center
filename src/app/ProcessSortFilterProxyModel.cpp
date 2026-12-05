#include "ProcessSortFilterProxyModel.hpp"

#include "ProcessTableModel.hpp"

namespace lcc::app {

ProcessSortFilterProxyModel::ProcessSortFilterProxyModel(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    applySort();
}

void ProcessSortFilterProxyModel::setSearchQuery(const QString& query) {
    const QString trimmed = query.trimmed();
    if (searchQuery_ == trimmed) {
        return;
    }
    beginFilterChange();
    searchQuery_ = trimmed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ProcessSortFilterProxyModel::setElevatedOnly(bool enabled) {
    if (elevatedOnly_ == enabled) {
        return;
    }
    beginFilterChange();
    elevatedOnly_ = enabled;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ProcessSortFilterProxyModel::setUnsignedOnly(bool enabled) {
    if (unsignedOnly_ == enabled) {
        return;
    }
    beginFilterChange();
    unsignedOnly_ = enabled;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterChanged();
}

void ProcessSortFilterProxyModel::setSortField(const QString& field) {
    if (sortField_ == field) {
        return;
    }
    sortField_ = field;
    applySort();
    emit sortChanged();
}

void ProcessSortFilterProxyModel::setSortDescending(bool desc) {
    if (sortDescending_ == desc) {
        return;
    }
    sortDescending_ = desc;
    applySort();
    emit sortChanged();
}

void ProcessSortFilterProxyModel::applySort() {
    sort(-1);
    sort(0, sortDescending_ ? Qt::DescendingOrder : Qt::AscendingOrder);
}

bool ProcessSortFilterProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const {
    const QModelIndex idx = sourceModel()->index(sourceRow, 0, sourceParent);
    if (!idx.isValid()) {
        return false;
    }

    if (elevatedOnly_ && !idx.data(ProcessTableModel::ElevatedRole).toBool()) {
        return false;
    }

    if (unsignedOnly_) {
        const int sig = idx.data(ProcessTableModel::SignatureRole).toInt();
        if (sig != static_cast<int>(SignatureStatus::Unsigned)
            && sig != static_cast<int>(SignatureStatus::InvalidOrUntrusted)) {
            return false;
        }
    }

    if (!searchQuery_.isEmpty()) {
        const QString name = idx.data(ProcessTableModel::NameRole).toString();
        const QString pidStr = QString::number(idx.data(ProcessTableModel::PidRole).toUInt());
        const QString pub = idx.data(ProcessTableModel::PublisherRole).toString();
        const QString path = idx.data(ProcessTableModel::ExecutablePathRole).toString();
        if (!name.contains(searchQuery_, Qt::CaseInsensitive)
            && !pidStr.contains(searchQuery_, Qt::CaseInsensitive)
            && !pub.contains(searchQuery_, Qt::CaseInsensitive)
            && !path.contains(searchQuery_, Qt::CaseInsensitive)) {
            return false;
        }
    }

    return true;
}

bool ProcessSortFilterProxyModel::lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const {
    if (sortField_ == QStringLiteral("memory")) {
        const qulonglong l = sourceLeft.data(ProcessTableModel::MemoryBytesRole).toULongLong();
        const qulonglong r = sourceRight.data(ProcessTableModel::MemoryBytesRole).toULongLong();
        if (l != r) return l < r;
    } else if (sortField_ == QStringLiteral("disk")) {
        const qulonglong l = sourceLeft.data(ProcessTableModel::DiskIoBytesRole).toULongLong();
        const qulonglong r = sourceRight.data(ProcessTableModel::DiskIoBytesRole).toULongLong();
        if (l != r) return l < r;
    } else if (sortField_ == QStringLiteral("pid")) {
        const uint l = sourceLeft.data(ProcessTableModel::PidRole).toUInt();
        const uint r = sourceRight.data(ProcessTableModel::PidRole).toUInt();
        if (l != r) return l < r;
    } else if (sortField_ == QStringLiteral("name")) {
        const QString l = sourceLeft.data(ProcessTableModel::NameRole).toString();
        const QString r = sourceRight.data(ProcessTableModel::NameRole).toString();
        const int cmp = l.compare(r, Qt::CaseInsensitive);
        if (cmp != 0) return cmp < 0;
    } else {
        // Default: CPU %
        const double l = sourceLeft.data(ProcessTableModel::CpuPercentRole).toDouble();
        const double r = sourceRight.data(ProcessTableModel::CpuPercentRole).toDouble();
        if (l != r) return l < r;
    }

    // Stable tie-breaker by PID so rows never jitter when metrics are equal
    return sourceLeft.data(ProcessTableModel::PidRole).toUInt()
        < sourceRight.data(ProcessTableModel::PidRole).toUInt();
}

} // namespace lcc::app
