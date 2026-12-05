#pragma once

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>

namespace lcc::app {

/// Renders curated Lucide SVG icons via Qt6::Svg (QSvgRenderer) with runtime stroke color
/// substitution, stroke-width="1.5" normalization, DPI-aware physical rasterization
/// (ceil(size * dpr)), and thread-safe QCache caching.
///
/// URL format: image://lcc-icons/<name>?color=<hex>&size=<logicalPx>&dpr=<dpr>
class LccSvgIconProvider final : public QQuickImageProvider {
public:
    static constexpr int kDefaultCacheCapacity = 512;
    static constexpr int kDefaultLogicalSize = 16;
    static constexpr int kMinLogicalSize = 8;
    static constexpr int kMaxLogicalSize = 128;
    static constexpr double kMinDpr = 1.0;
    static constexpr double kMaxDpr = 4.0;

    explicit LccSvgIconProvider(int maxCacheEntries = kDefaultCacheCapacity);
    ~LccSvgIconProvider() override = default;

    LccSvgIconProvider(const LccSvgIconProvider&) = delete;
    LccSvgIconProvider& operator=(const LccSvgIconProvider&) = delete;

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

    [[nodiscard]] uint64_t cacheHitCount() const noexcept;
    [[nodiscard]] uint64_t cacheMissCount() const noexcept;
    [[nodiscard]] int cacheSize() const;
    void clearCache();

    /// Returns the sorted list of bundled Lucide icon names (without ".svg" suffix).
    [[nodiscard]] static QStringList availableIcons();

    /// Validates an icon name against ^[a-z0-9-]+$ (blocks path traversal and invalid chars).
    [[nodiscard]] static bool isValidIconName(const QString& name);

private:
    struct ParsedRequest {
        QString name;
        QString rgbHex;
        double strokeOpacity{1.0};
        QString normalizedColorKey;
        int logicalSize{kDefaultLogicalSize};
        double dpr{1.0};
        int physicalPixels{kDefaultLogicalSize};
        bool valid{false};
    };

    [[nodiscard]] static ParsedRequest parseRequest(const QString& id, const QSize& requestedSize);
    [[nodiscard]] static QImage renderSvg(const ParsedRequest& req);

    mutable QMutex cacheMutex_;
    QCache<QString, QImage> cache_;
    std::atomic<uint64_t> cacheHits_{0};
    std::atomic<uint64_t> cacheMisses_{0};
};

} // namespace lcc::app
