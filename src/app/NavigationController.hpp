#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <vector>

namespace lcc::app {

/// Layer 2 navigation state controller for the 9 top-level Application Shell routes
/// (7 core modules + bottom-pinned Audit Log and Settings per DESIGN_SYSTEM.md §4).
///
/// Pure QtCore/QObject state container with zero <windows.h> and zero Layer 3 -> QML coupling.
class NavigationController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString currentRouteId READ currentRouteId WRITE setCurrentRouteId NOTIFY currentRouteChanged)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY currentRouteChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY currentRouteChanged)
    Q_PROPERTY(QString currentSubtitle READ currentSubtitle NOTIFY currentRouteChanged)
    Q_PROPERTY(QString currentIconName READ currentIconName NOTIFY currentRouteChanged)
    Q_PROPERTY(int routeCount READ routeCount CONSTANT)
    Q_PROPERTY(QVariantList routes READ routes CONSTANT)
    Q_PROPERTY(QVariantList primaryRoutes READ primaryRoutes CONSTANT)
    Q_PROPERTY(QVariantList footerRoutes READ footerRoutes CONSTANT)

public:
    struct RouteDescriptor {
        QString id;
        QString title;
        QString subtitle;
        QString iconName;
        QString section; // "primary" | "footer"
    };

    explicit NavigationController(QObject* parent = nullptr);
    ~NavigationController() override = default;

    NavigationController(const NavigationController&) = delete;
    NavigationController& operator=(const NavigationController&) = delete;

    [[nodiscard]] QString currentRouteId() const;
    [[nodiscard]] int currentIndex() const noexcept;
    [[nodiscard]] QString currentTitle() const;
    [[nodiscard]] QString currentSubtitle() const;
    [[nodiscard]] QString currentIconName() const;
    [[nodiscard]] int routeCount() const noexcept;

    [[nodiscard]] QVariantList routes() const;
    [[nodiscard]] QVariantList primaryRoutes() const;
    [[nodiscard]] QVariantList footerRoutes() const;

    void setCurrentRouteId(const QString& routeId);

    Q_INVOKABLE bool navigateTo(const QString& routeId);
    Q_INVOKABLE bool navigateToIndex(int index);
    Q_INVOKABLE bool navigateRelative(int delta, bool wrap = false);
    Q_INVOKABLE bool hasRoute(const QString& routeId) const;
    Q_INVOKABLE QVariantMap routeById(const QString& routeId) const;

signals:
    void currentRouteChanged();
    void routeActivated(const QString& routeId);

private:
    [[nodiscard]] int indexOfRoute(const QString& routeId) const;
    [[nodiscard]] QVariantMap toVariantMap(int index) const;

    std::vector<RouteDescriptor> routes_;
    int currentIndex_{0};
};

} // namespace lcc::app
