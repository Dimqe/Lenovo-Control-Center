#pragma once

#include <QSortFilterProxyModel>
#include <QString>

namespace lcc::app {

/// Proxy model providing live search, Elevated/Unsigned filtering, and sorting
/// over ProcessTableModel without resetting selection or scroll state.
class ProcessSortFilterProxyModel final : public QSortFilterProxyModel {
    Q_OBJECT

    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(bool elevatedOnly READ elevatedOnly WRITE setElevatedOnly NOTIFY filterChanged)
    Q_PROPERTY(bool unsignedOnly READ unsignedOnly WRITE setUnsignedOnly NOTIFY filterChanged)
    Q_PROPERTY(QString sortField READ sortField WRITE setSortField NOTIFY sortChanged)
    Q_PROPERTY(bool sortDescending READ sortDescending WRITE setSortDescending NOTIFY sortChanged)

public:
    explicit ProcessSortFilterProxyModel(QObject* parent = nullptr);

    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);

    [[nodiscard]] bool elevatedOnly() const noexcept { return elevatedOnly_; }
    void setElevatedOnly(bool enabled);

    [[nodiscard]] bool unsignedOnly() const noexcept { return unsignedOnly_; }
    void setUnsignedOnly(bool enabled);

    [[nodiscard]] QString sortField() const { return sortField_; }
    void setSortField(const QString& field);

    [[nodiscard]] bool sortDescending() const noexcept { return sortDescending_; }
    void setSortDescending(bool desc);

signals:
    void filterChanged();
    void sortChanged();

protected:
    [[nodiscard]] bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    [[nodiscard]] bool lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const override;

private:
    void applySort();

    QString searchQuery_;
    bool elevatedOnly_{false};
    bool unsignedOnly_{false};
    QString sortField_{QStringLiteral("cpu")};
    bool sortDescending_{true};
};

} // namespace lcc::app
