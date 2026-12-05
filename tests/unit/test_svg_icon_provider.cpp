#include "LccSvgIconProvider.hpp"

#include <QColor>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QSize>
#include <QString>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>

namespace {

int countOpaquePixelsMatchingColor(const QImage& image, const QColor& expected, int tolerance = 12) {
    int matching = 0;
    const QImage argb = image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < argb.height(); ++y) {
        for (int x = 0; x < argb.width(); ++x) {
            const QColor px = argb.pixelColor(x, y);
            if (px.alpha() < 128) {
                continue;
            }
            if (std::abs(px.red() - expected.red()) <= tolerance
                && std::abs(px.green() - expected.green()) <= tolerance
                && std::abs(px.blue() - expected.blue()) <= tolerance) {
                ++matching;
            }
        }
    }
    return matching;
}

TEST(SvgIconProviderTest, BundledIconsAndFontsExistInQrc) {
    const QStringList icons = lcc::app::LccSvgIconProvider::availableIcons();
    EXPECT_GE(icons.size(), 35);
    EXPECT_LE(icons.size(), 45);
    EXPECT_TRUE(icons.contains(QStringLiteral("check")));
    EXPECT_TRUE(icons.contains(QStringLiteral("loader-circle")));
    EXPECT_TRUE(icons.contains(QStringLiteral("triangle-exclamation-point")));
    EXPECT_TRUE(icons.contains(QStringLiteral("circle-exclamation-point")));
    EXPECT_TRUE(icons.contains(QStringLiteral("shield-exclamation-point")));

    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/Inter-Regular.ttf")));
    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/Inter-Medium.ttf")));
    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/Inter-SemiBold.ttf")));
    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/JetBrainsMono-Regular.ttf")));
    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/JetBrainsMono-Medium.ttf")));
    EXPECT_TRUE(QFile::exists(QStringLiteral(":/fonts/JetBrainsMono-SemiBold.ttf")));
}

TEST(SvgIconProviderTest, RendersPhysicalPixelsAt100_125_150_Dpr) {
    lcc::app::LccSvgIconProvider provider;

    QSize outSize;
    const QImage img100 = provider.requestImage(
        QStringLiteral("check?color=FAFAFA&size=16&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(img100.isNull());
    EXPECT_EQ(img100.size(), QSize(16, 16));
    EXPECT_EQ(outSize, QSize(16, 16));
    EXPECT_DOUBLE_EQ(img100.devicePixelRatio(), 1.0);

    const QImage img125 = provider.requestImage(
        QStringLiteral("check?color=FAFAFA&size=16&dpr=1.25"), &outSize, QSize());
    ASSERT_FALSE(img125.isNull());
    EXPECT_EQ(img125.size(), QSize(20, 20)); // ceil(16 * 1.25) == 20
    EXPECT_EQ(outSize, QSize(20, 20));
    EXPECT_DOUBLE_EQ(img125.devicePixelRatio(), 1.25);

    const QImage img150 = provider.requestImage(
        QStringLiteral("check?color=FAFAFA&size=16&dpr=1.5"), &outSize, QSize());
    ASSERT_FALSE(img150.isNull());
    EXPECT_EQ(img150.size(), QSize(24, 24)); // ceil(16 * 1.5) == 24
    EXPECT_EQ(outSize, QSize(24, 24));
    EXPECT_DOUBLE_EQ(img150.devicePixelRatio(), 1.5);

    const QImage img20at125 = provider.requestImage(
        QStringLiteral("inbox?color=FAFAFA&size=20&dpr=1.25"), &outSize, QSize());
    ASSERT_FALSE(img20at125.isNull());
    EXPECT_EQ(img20at125.size(), QSize(25, 25)); // ceil(20 * 1.25) == 25
    EXPECT_DOUBLE_EQ(img20at125.devicePixelRatio(), 1.25);
}

TEST(SvgIconProviderTest, SubstitutesStrokeColorAccurately) {
    lcc::app::LccSvgIconProvider provider;
    QSize outSize;

    const QImage green = provider.requestImage(
        QStringLiteral("check?color=%2322C55E&size=24&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(green.isNull());
    EXPECT_GT(countOpaquePixelsMatchingColor(green, QColor(0x22, 0xC5, 0x5E)), 5);
    EXPECT_EQ(countOpaquePixelsMatchingColor(green, QColor(0xEF, 0x44, 0x44)), 0);

    const QImage red = provider.requestImage(
        QStringLiteral("check?color=EF4444&size=24&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(red.isNull());
    EXPECT_GT(countOpaquePixelsMatchingColor(red, QColor(0xEF, 0x44, 0x44)), 5);
    EXPECT_EQ(countOpaquePixelsMatchingColor(red, QColor(0x22, 0xC5, 0x5E)), 0);
}

TEST(SvgIconProviderTest, CachesRenderedImagesAndSeparatesKeys) {
    lcc::app::LccSvgIconProvider provider;
    QSize outSize;

    EXPECT_EQ(provider.cacheHitCount(), 0u);
    EXPECT_EQ(provider.cacheMissCount(), 0u);
    EXPECT_EQ(provider.cacheSize(), 0);

    const QImage first = provider.requestImage(
        QStringLiteral("search?color=A1A1AA&size=16&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(first.isNull());
    EXPECT_EQ(provider.cacheMissCount(), 1u);
    EXPECT_EQ(provider.cacheHitCount(), 0u);
    EXPECT_EQ(provider.cacheSize(), 1);

    // Same name, color (case-insensitive / with #), and physical pixel size -> cache hit
    const QImage second = provider.requestImage(
        QStringLiteral("search?color=%23a1a1aa&size=16&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(second.isNull());
    EXPECT_EQ(provider.cacheMissCount(), 1u);
    EXPECT_EQ(provider.cacheHitCount(), 1u);
    EXPECT_EQ(provider.cacheSize(), 1);

    // Different DPR -> different physical pixels -> cache miss
    const QImage third = provider.requestImage(
        QStringLiteral("search?color=A1A1AA&size=16&dpr=1.5"), &outSize, QSize());
    ASSERT_FALSE(third.isNull());
    EXPECT_EQ(provider.cacheMissCount(), 2u);
    EXPECT_EQ(provider.cacheHitCount(), 1u);
    EXPECT_EQ(provider.cacheSize(), 2);

    // Different color -> cache miss
    const QImage fourth = provider.requestImage(
        QStringLiteral("search?color=3B82F6&size=16&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(fourth.isNull());
    EXPECT_EQ(provider.cacheMissCount(), 3u);
    EXPECT_EQ(provider.cacheSize(), 3);

    provider.clearCache();
    EXPECT_EQ(provider.cacheSize(), 0);
}

TEST(SvgIconProviderTest, RejectsInvalidAndTraversalNamesSafely) {
    lcc::app::LccSvgIconProvider provider;
    QSize outSize(99, 99);

    EXPECT_FALSE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("")));
    EXPECT_FALSE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("../check")));
    EXPECT_FALSE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("foo/bar")));
    EXPECT_FALSE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("check.svg")));
    EXPECT_FALSE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("CHECK")));
    EXPECT_TRUE(lcc::app::LccSvgIconProvider::isValidIconName(QStringLiteral("gamepad-2")));

    const QImage traversal = provider.requestImage(
        QStringLiteral("../fonts/Inter-Regular.ttf"), &outSize, QSize());
    EXPECT_TRUE(traversal.isNull());
    EXPECT_EQ(outSize, QSize(0, 0));

    const QImage unknown = provider.requestImage(
        QStringLiteral("nonexistent-icon-xyz"), &outSize, QSize());
    EXPECT_TRUE(unknown.isNull());
    EXPECT_EQ(outSize, QSize(0, 0));
}

TEST(SvgIconProviderTest, ClampsOutOfRangeSizeAndDprAndFallsBackOnBadColor) {
    lcc::app::LccSvgIconProvider provider;
    QSize outSize;

    const QImage clampedLow = provider.requestImage(
        QStringLiteral("check?color=not-a-color&size=2&dpr=0.25"), &outSize, QSize());
    ASSERT_FALSE(clampedLow.isNull());
    EXPECT_EQ(clampedLow.size(), QSize(8, 8));
    EXPECT_DOUBLE_EQ(clampedLow.devicePixelRatio(), 1.0);

    // Fallback color is #FAFAFA when color parameter is invalid
    const QImage badColor = provider.requestImage(
        QStringLiteral("check?color=not-a-color&size=24&dpr=1.0"), &outSize, QSize());
    ASSERT_FALSE(badColor.isNull());
    EXPECT_GT(countOpaquePixelsMatchingColor(badColor, QColor(0xFA, 0xFA, 0xFA)), 5);

    const QImage clampedHigh = provider.requestImage(
        QStringLiteral("check?color=FAFAFA&size=500&dpr=10.0"), &outSize, QSize());
    ASSERT_FALSE(clampedHigh.isNull());
    EXPECT_EQ(clampedHigh.size(), QSize(512, 512)); // 128 * 4.0
    EXPECT_DOUBLE_EQ(clampedHigh.devicePixelRatio(), 4.0);
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
