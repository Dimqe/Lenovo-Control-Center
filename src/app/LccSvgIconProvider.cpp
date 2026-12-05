#include "LccSvgIconProvider.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QMutexLocker>
#include <QPainter>
#include <QSvgRenderer>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace {

void ensureLccResourcesInitialized() {
    static const bool initialized = []() {
        Q_INIT_RESOURCE(resources);
        return true;
    }();
    (void)initialized;
}

bool isHexChar(QChar ch) noexcept {
    const ushort u = ch.unicode();
    return (u >= u'0' && u <= u'9')
        || (u >= u'a' && u <= u'f')
        || (u >= u'A' && u <= u'F');
}

struct ParsedColor {
    QString rgbHex;
    double opacity{1.0};
    QString normalizedKey;
};

ParsedColor parseHexColor(const QString& rawColor) {
    constexpr auto kFallback = "#FAFAFA";
    QString cleaned = QUrl::fromPercentEncoding(rawColor.toUtf8()).trimmed();
    if (cleaned.startsWith(QLatin1Char('#'))) {
        cleaned.remove(0, 1);
    }

    const int len = cleaned.size();
    if (len != 6 && len != 8) {
        return {QString::fromLatin1(kFallback), 1.0, QString::fromLatin1(kFallback)};
    }

    for (QChar ch : cleaned) {
        if (!isHexChar(ch)) {
            return {QString::fromLatin1(kFallback), 1.0, QString::fromLatin1(kFallback)};
        }
    }

    const QString upper = cleaned.toUpper();
    if (len == 6) {
        const QString hex = QLatin1Char('#') + upper;
        return {hex, 1.0, hex};
    }

    // 8-digit #AARRGGBB (Qt QML color format)
    bool ok = false;
    const int alpha = upper.left(2).toInt(&ok, 16);
    if (!ok) {
        return {QString::fromLatin1(kFallback), 1.0, QString::fromLatin1(kFallback)};
    }

    const QString rgbHex = QLatin1Char('#') + upper.mid(2, 6);
    const double opacity = static_cast<double>(alpha) / 255.0;
    return {rgbHex, opacity, QLatin1Char('#') + upper};
}

} // namespace

namespace lcc::app {

LccSvgIconProvider::LccSvgIconProvider(int maxCacheEntries)
    : QQuickImageProvider(QQuickImageProvider::Image),
      cache_(std::max(1, maxCacheEntries)) {
    ensureLccResourcesInitialized();
}

bool LccSvgIconProvider::isValidIconName(const QString& name) {
    if (name.isEmpty() || name.size() > 64) {
        return false;
    }

    for (QChar ch : name) {
        const ushort u = ch.unicode();
        const bool allowed = (u >= u'a' && u <= u'z')
            || (u >= u'0' && u <= u'9')
            || (u == u'-');
        if (!allowed) {
            return false;
        }
    }

    return !name.startsWith(QLatin1Char('-')) && !name.endsWith(QLatin1Char('-'));
}

QStringList LccSvgIconProvider::availableIcons() {
    ensureLccResourcesInitialized();
    QDir dir(QStringLiteral(":/icons/lucide"));
    const QStringList entries = dir.entryList(
        QStringList{QStringLiteral("*.svg")},
        QDir::Files,
        QDir::Name);

    QStringList names;
    names.reserve(entries.size());
    for (const QString& file : entries) {
        names.append(file.left(file.size() - 4));
    }
    return names;
}

LccSvgIconProvider::ParsedRequest LccSvgIconProvider::parseRequest(
    const QString& id,
    const QSize& requestedSize) {
    ParsedRequest req;

    const qsizetype queryPos = id.indexOf(QLatin1Char('?'));
    const QString namePart = (queryPos >= 0) ? id.left(queryPos) : id;
    const QString queryPart = (queryPos >= 0) ? id.mid(queryPos + 1) : QString();

    if (!isValidIconName(namePart)) {
        return req;
    }

    req.name = namePart;

    const QUrlQuery query(queryPart);
    const ParsedColor color = parseHexColor(query.queryItemValue(QStringLiteral("color")));
    req.rgbHex = color.rgbHex;
    req.strokeOpacity = color.opacity;
    req.normalizedColorKey = color.normalizedKey;

    int logicalSize = kDefaultLogicalSize;
    if (query.hasQueryItem(QStringLiteral("size"))) {
        bool ok = false;
        const double parsedSize = query.queryItemValue(QStringLiteral("size")).toDouble(&ok);
        if (ok && std::isfinite(parsedSize)) {
            logicalSize = static_cast<int>(std::lround(parsedSize));
        }
    } else if (requestedSize.width() > 0) {
        logicalSize = requestedSize.width();
    }
    req.logicalSize = std::clamp(logicalSize, kMinLogicalSize, kMaxLogicalSize);

    double dpr = 1.0;
    if (query.hasQueryItem(QStringLiteral("dpr"))) {
        bool ok = false;
        const double parsedDpr = query.queryItemValue(QStringLiteral("dpr")).toDouble(&ok);
        if (ok && std::isfinite(parsedDpr)) {
            dpr = parsedDpr;
        }
    }
    req.dpr = std::clamp(dpr, kMinDpr, kMaxDpr);

    req.physicalPixels = std::max(
        1,
        static_cast<int>(std::ceil(static_cast<double>(req.logicalSize) * req.dpr)));
    req.valid = true;
    return req;
}

QImage LccSvgIconProvider::renderSvg(const ParsedRequest& req) {
    const QString resourcePath =
        QStringLiteral(":/icons/lucide/") + req.name + QStringLiteral(".svg");
    QFile file(resourcePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }

    QByteArray svgBytes = file.readAll();
    if (svgBytes.isEmpty()) {
        return {};
    }

    QByteArray strokeReplacement = "stroke=\"" + req.rgbHex.toLatin1() + "\"";
    if (req.strokeOpacity < 1.0) {
        strokeReplacement += " stroke-opacity=\""
            + QByteArray::number(req.strokeOpacity, 'f', 4) + "\"";
    }

    svgBytes.replace("stroke=\"currentColor\"", strokeReplacement);
    svgBytes.replace("stroke-width=\"2\"", "stroke-width=\"1.5\"");

    QSvgRenderer renderer(svgBytes);
    if (!renderer.isValid()) {
        return {};
    }

    QImage image(req.physicalPixels, req.physicalPixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    renderer.render(&painter, QRectF(0.0, 0.0, req.physicalPixels, req.physicalPixels));
    painter.end();

    return image;
}

QImage LccSvgIconProvider::requestImage(
    const QString& id,
    QSize* size,
    const QSize& requestedSize) {
    const ParsedRequest req = parseRequest(id, requestedSize);
    if (!req.valid) {
        if (size) {
            *size = QSize(0, 0);
        }
        return {};
    }

    const QString cacheKey = req.name
        + QLatin1Char('|') + req.normalizedColorKey
        + QLatin1Char('|') + QString::number(req.physicalPixels);

    {
        QMutexLocker locker(&cacheMutex_);
        if (const QImage* cached = cache_.object(cacheKey)) {
            cacheHits_.fetch_add(1, std::memory_order_relaxed);
            QImage copy = *cached;
            copy.setDevicePixelRatio(req.dpr);
            if (size) {
                *size = copy.size();
            }
            return copy;
        }
    }

    cacheMisses_.fetch_add(1, std::memory_order_relaxed);
    QImage rendered = renderSvg(req);
    if (rendered.isNull()) {
        if (size) {
            *size = QSize(0, 0);
        }
        return {};
    }

    {
        QMutexLocker locker(&cacheMutex_);
        cache_.insert(cacheKey, new QImage(rendered), 1);
    }

    rendered.setDevicePixelRatio(req.dpr);
    if (size) {
        *size = rendered.size();
    }
    return rendered;
}

uint64_t LccSvgIconProvider::cacheHitCount() const noexcept {
    return cacheHits_.load(std::memory_order_relaxed);
}

uint64_t LccSvgIconProvider::cacheMissCount() const noexcept {
    return cacheMisses_.load(std::memory_order_relaxed);
}

int LccSvgIconProvider::cacheSize() const {
    QMutexLocker locker(&cacheMutex_);
    return cache_.size();
}

void LccSvgIconProvider::clearCache() {
    QMutexLocker locker(&cacheMutex_);
    cache_.clear();
}

} // namespace lcc::app
