#include "NavigationController.hpp"

#include <algorithm>

namespace lcc::app {

NavigationController::NavigationController(QObject* parent)
    : QObject(parent) {
    routes_ = {
        {
            QStringLiteral("dashboard"),
            QStringLiteral("Dashboard"),
            QStringLiteral("Real-time CPU, GPU, memory, and system health overview"),
            QStringLiteral("layout-dashboard"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("hardware"),
            QStringLiteral("Hardware"),
            QStringLiteral("CPU topology, GPU, SMBIOS memory, storage, and sensor inventory"),
            QStringLiteral("cpu"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("processes"),
            QStringLiteral("Processes"),
            QStringLiteral("Virtualized process monitor, trust verification, and safe controls"),
            QStringLiteral("activity"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("optimizer"),
            QStringLiteral("Optimizer"),
            QStringLiteral("Startup manager, safe temp cleaner, storage analyzer, and curated settings"),
            QStringLiteral("sliders-horizontal"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("launcher"),
            QStringLiteral("App Launcher"),
            QStringLiteral("Keyboard command palette, application index, and custom actions"),
            QStringLiteral("command"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("automation"),
            QStringLiteral("Automation"),
            QStringLiteral("Event-driven triggers, typed actions, and PowerShell job rules"),
            QStringLiteral("workflow"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("gaming"),
            QStringLiteral("Gaming"),
            QStringLiteral("Game profiles, anti-cheat-safe HUD, and session telemetry"),
            QStringLiteral("gamepad-2"),
            QStringLiteral("primary"),
        },
        {
            QStringLiteral("audit"),
            QStringLiteral("Audit Log"),
            QStringLiteral("Chronological history of system changes, diffs, and verified rollbacks"),
            QStringLiteral("scroll-text"),
            QStringLiteral("footer"),
        },
        {
            QStringLiteral("settings"),
            QStringLiteral("Settings"),
            QStringLiteral("Application preferences, reduced motion, hotkeys, and licenses"),
            QStringLiteral("settings"),
            QStringLiteral("footer"),
        },
    };
}

QString NavigationController::currentRouteId() const {
    return routes_[static_cast<size_t>(currentIndex_)].id;
}

int NavigationController::currentIndex() const noexcept {
    return currentIndex_;
}

QString NavigationController::currentTitle() const {
    return routes_[static_cast<size_t>(currentIndex_)].title;
}

QString NavigationController::currentSubtitle() const {
    return routes_[static_cast<size_t>(currentIndex_)].subtitle;
}

QString NavigationController::currentIconName() const {
    return routes_[static_cast<size_t>(currentIndex_)].iconName;
}

int NavigationController::routeCount() const noexcept {
    return static_cast<int>(routes_.size());
}

QVariantList NavigationController::routes() const {
    QVariantList list;
    list.reserve(static_cast<qsizetype>(routes_.size()));
    for (int i = 0; i < static_cast<int>(routes_.size()); ++i) {
        list.append(toVariantMap(i));
    }
    return list;
}

QVariantList NavigationController::primaryRoutes() const {
    QVariantList list;
    for (int i = 0; i < static_cast<int>(routes_.size()); ++i) {
        if (routes_[static_cast<size_t>(i)].section == QStringLiteral("primary")) {
            list.append(toVariantMap(i));
        }
    }
    return list;
}

QVariantList NavigationController::footerRoutes() const {
    QVariantList list;
    for (int i = 0; i < static_cast<int>(routes_.size()); ++i) {
        if (routes_[static_cast<size_t>(i)].section == QStringLiteral("footer")) {
            list.append(toVariantMap(i));
        }
    }
    return list;
}

void NavigationController::setCurrentRouteId(const QString& routeId) {
    (void)navigateTo(routeId);
}

bool NavigationController::navigateTo(const QString& routeId) {
    const int targetIndex = indexOfRoute(routeId);
    if (targetIndex < 0) {
        return false;
    }
    return navigateToIndex(targetIndex);
}

bool NavigationController::navigateToIndex(int index) {
    if (index < 0 || index >= static_cast<int>(routes_.size())) {
        return false;
    }
    if (index == currentIndex_) {
        return true;
    }
    currentIndex_ = index;
    emit currentRouteChanged();
    emit routeActivated(routes_[static_cast<size_t>(currentIndex_)].id);
    return true;
}

bool NavigationController::navigateRelative(int delta, bool wrap) {
    if (routes_.empty() || delta == 0) {
        return true;
    }
    const int count = static_cast<int>(routes_.size());
    int target = currentIndex_ + delta;
    if (wrap) {
        target = ((target % count) + count) % count;
    } else {
        target = std::clamp(target, 0, count - 1);
    }
    return navigateToIndex(target);
}

bool NavigationController::hasRoute(const QString& routeId) const {
    return indexOfRoute(routeId) >= 0;
}

QVariantMap NavigationController::routeById(const QString& routeId) const {
    const int idx = indexOfRoute(routeId);
    if (idx < 0) {
        return {};
    }
    return toVariantMap(idx);
}

int NavigationController::indexOfRoute(const QString& routeId) const {
    if (routeId.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < static_cast<int>(routes_.size()); ++i) {
        if (routes_[static_cast<size_t>(i)].id == routeId) {
            return i;
        }
    }
    return -1;
}

QVariantMap NavigationController::toVariantMap(int index) const {
    const auto& r = routes_[static_cast<size_t>(index)];
    QVariantMap map;
    map.insert(QStringLiteral("id"), r.id);
    map.insert(QStringLiteral("title"), r.title);
    map.insert(QStringLiteral("subtitle"), r.subtitle);
    map.insert(QStringLiteral("iconName"), r.iconName);
    map.insert(QStringLiteral("section"), r.section);
    map.insert(QStringLiteral("index"), index);
    return map;
}

} // namespace lcc::app
