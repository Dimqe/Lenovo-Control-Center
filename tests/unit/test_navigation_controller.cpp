#include "LccSvgIconProvider.hpp"
#include "NavigationController.hpp"

#include <QGuiApplication>
#include <QSignalSpy>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <gtest/gtest.h>

namespace {

TEST(NavigationControllerTest, ExposesNineRoutesWithBundledLucideIcons) {
    lcc::app::NavigationController nav;

    EXPECT_EQ(nav.routeCount(), 9);
    EXPECT_EQ(nav.currentIndex(), 0);
    EXPECT_EQ(nav.currentRouteId(), QStringLiteral("dashboard"));
    EXPECT_EQ(nav.currentTitle(), QStringLiteral("Dashboard"));
    EXPECT_EQ(nav.currentIconName(), QStringLiteral("layout-dashboard"));
    EXPECT_FALSE(nav.currentSubtitle().isEmpty());

    const QVariantList allRoutes = nav.routes();
    const QVariantList primary = nav.primaryRoutes();
    const QVariantList footer = nav.footerRoutes();

    EXPECT_EQ(allRoutes.size(), 9);
    EXPECT_EQ(primary.size(), 7);
    EXPECT_EQ(footer.size(), 2);

    const QStringList expectedIds = {
        QStringLiteral("dashboard"),
        QStringLiteral("hardware"),
        QStringLiteral("processes"),
        QStringLiteral("optimizer"),
        QStringLiteral("launcher"),
        QStringLiteral("automation"),
        QStringLiteral("gaming"),
        QStringLiteral("audit"),
        QStringLiteral("settings"),
    };

    const QStringList bundledIcons = lcc::app::LccSvgIconProvider::availableIcons();
    for (int i = 0; i < expectedIds.size(); ++i) {
        const QVariantMap item = allRoutes.at(i).toMap();
        EXPECT_EQ(item.value(QStringLiteral("id")).toString(), expectedIds.at(i));
        EXPECT_EQ(item.value(QStringLiteral("index")).toInt(), i);
        EXPECT_FALSE(item.value(QStringLiteral("title")).toString().isEmpty());
        EXPECT_FALSE(item.value(QStringLiteral("subtitle")).toString().isEmpty());
        const QString icon = item.value(QStringLiteral("iconName")).toString();
        EXPECT_TRUE(bundledIcons.contains(icon))
            << "Missing bundled Lucide icon for route "
            << expectedIds.at(i).toStdString()
            << ": " << icon.toStdString();
    }
}

TEST(NavigationControllerTest, NavigateToUpdatesStateEmitsOnceAndRejectsUnknown) {
    lcc::app::NavigationController nav;
    QSignalSpy changedSpy(&nav, &lcc::app::NavigationController::currentRouteChanged);
    QSignalSpy activatedSpy(&nav, &lcc::app::NavigationController::routeActivated);

    EXPECT_TRUE(nav.navigateTo(QStringLiteral("processes")));
    EXPECT_EQ(nav.currentRouteId(), QStringLiteral("processes"));
    EXPECT_EQ(nav.currentIndex(), 2);
    EXPECT_EQ(nav.currentTitle(), QStringLiteral("Processes"));
    EXPECT_EQ(nav.currentIconName(), QStringLiteral("activity"));
    EXPECT_EQ(changedSpy.count(), 1);
    EXPECT_EQ(activatedSpy.count(), 1);
    EXPECT_EQ(activatedSpy.at(0).at(0).toString(), QStringLiteral("processes"));

    // Idempotent navigation to current route does not re-emit
    EXPECT_TRUE(nav.navigateTo(QStringLiteral("processes")));
    EXPECT_EQ(changedSpy.count(), 1);
    EXPECT_EQ(activatedSpy.count(), 1);

    // Unknown / empty / case-mismatched route IDs are rejected without changing state
    EXPECT_FALSE(nav.navigateTo(QString()));
    EXPECT_FALSE(nav.navigateTo(QStringLiteral("unknown-route")));
    EXPECT_FALSE(nav.navigateTo(QStringLiteral("Processes")));
    EXPECT_EQ(nav.currentRouteId(), QStringLiteral("processes"));
    EXPECT_EQ(changedSpy.count(), 1);
}

TEST(NavigationControllerTest, NavigateByIndexAndRelativeClampsOrWraps) {
    lcc::app::NavigationController nav;
    QSignalSpy changedSpy(&nav, &lcc::app::NavigationController::currentRouteChanged);

    EXPECT_FALSE(nav.navigateToIndex(-1));
    EXPECT_FALSE(nav.navigateToIndex(9));
    EXPECT_EQ(nav.currentIndex(), 0);
    EXPECT_EQ(changedSpy.count(), 0);

    // Clamp at start when moving backward without wrap
    EXPECT_TRUE(nav.navigateRelative(-1, false));
    EXPECT_EQ(nav.currentIndex(), 0);
    EXPECT_EQ(changedSpy.count(), 0);

    // Wrap backward from index 0 -> last index (settings)
    EXPECT_TRUE(nav.navigateRelative(-1, true));
    EXPECT_EQ(nav.currentIndex(), 8);
    EXPECT_EQ(nav.currentRouteId(), QStringLiteral("settings"));
    EXPECT_EQ(changedSpy.count(), 1);

    // Clamp at end when moving forward without wrap
    EXPECT_TRUE(nav.navigateRelative(1, false));
    EXPECT_EQ(nav.currentIndex(), 8);
    EXPECT_EQ(changedSpy.count(), 1);

    // Wrap forward from index 8 -> index 0 (dashboard)
    EXPECT_TRUE(nav.navigateRelative(1, true));
    EXPECT_EQ(nav.currentIndex(), 0);
    EXPECT_EQ(nav.currentRouteId(), QStringLiteral("dashboard"));
    EXPECT_EQ(changedSpy.count(), 2);

    // Delta 0 is a no-op
    EXPECT_TRUE(nav.navigateRelative(0, false));
    EXPECT_EQ(nav.currentIndex(), 0);
    EXPECT_EQ(changedSpy.count(), 2);
}

TEST(NavigationControllerTest, RouteLookupHelpersHandleValidAndMissingIds) {
    lcc::app::NavigationController nav;

    EXPECT_TRUE(nav.hasRoute(QStringLiteral("audit")));
    EXPECT_FALSE(nav.hasRoute(QStringLiteral("nonexistent")));

    const QVariantMap audit = nav.routeById(QStringLiteral("audit"));
    EXPECT_EQ(audit.value(QStringLiteral("id")).toString(), QStringLiteral("audit"));
    EXPECT_EQ(audit.value(QStringLiteral("title")).toString(), QStringLiteral("Audit Log"));
    EXPECT_EQ(audit.value(QStringLiteral("iconName")).toString(), QStringLiteral("scroll-text"));
    EXPECT_EQ(audit.value(QStringLiteral("section")).toString(), QStringLiteral("footer"));
    EXPECT_EQ(audit.value(QStringLiteral("index")).toInt(), 7);

    EXPECT_TRUE(nav.routeById(QStringLiteral("nonexistent")).isEmpty());
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
