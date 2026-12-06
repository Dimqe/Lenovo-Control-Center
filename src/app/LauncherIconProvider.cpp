#include "LauncherIconProvider.hpp"

#include <QColor>
#include <QPainter>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lcc::app {

namespace {

QImage makeFallbackIcon(int pixelSize) {
    const int px = std::clamp(pixelSize, 16, 128);
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QColor(0xA1, 0xA1, 0xAA));
    painter.setBrush(QColor(0x18, 0x18, 0x1C));
    const qreal margin = std::max(1.5, px * 0.12);
    painter.drawRoundedRect(QRectF(margin, margin, px - margin * 2.0, px - margin * 2.0), px * 0.2, px * 0.2);
    return img;
}

} // namespace

LauncherIconProvider::LauncherIconProvider(
    std::shared_ptr<platform::win32::ShellIconCache> iconCache)
    : QQuickImageProvider(
          QQuickImageProvider::Image,
          QQmlImageProviderBase::ForceAsynchronousImageLoading)
    , iconCache_(std::move(iconCache))
    , memoryCache_(256) {}

QImage LauncherIconProvider::requestImage(
    const QString& id,
    QSize* size,
    const QSize& requestedSize) {
    const int queryPos = id.indexOf(QLatin1Char('?'));
    const QString encodedPath = (queryPos >= 0) ? id.left(queryPos) : id;
    const QString rawQuery = (queryPos >= 0) ? id.mid(queryPos + 1) : QString{};

    int logicalSize = 24;
    double dpr = 1.0;
    if (!rawQuery.isEmpty()) {
        const QUrlQuery query(rawQuery);
        bool ok = false;
        if (const int parsedSize = query.queryItemValue(QStringLiteral("size")).toInt(&ok); ok && parsedSize > 0) {
            logicalSize = std::clamp(parsedSize, 12, 128);
        }
        if (const double parsedDpr = query.queryItemValue(QStringLiteral("dpr")).toDouble(&ok); ok && parsedDpr > 0.0) {
            dpr = std::clamp(parsedDpr, 1.0, 4.0);
        }
    }
    if (requestedSize.width() > 0) {
        logicalSize = std::clamp(requestedSize.width(), 12, 128);
    }

    const int targetPx = std::max(16, static_cast<int>(std::ceil(logicalSize * dpr)));
    const QString decodedPath = QUrl::fromPercentEncoding(encodedPath.toUtf8());
    const QString cacheKey = decodedPath + QLatin1Char('@') + QString::number(targetPx);

    {
        QMutexLocker lock(&cacheMutex_);
        if (const QImage* cached = memoryCache_.object(cacheKey); cached != nullptr) {
            if (size != nullptr) {
                *size = cached->size();
            }
            return *cached;
        }
    }

    QImage result;
    if (iconCache_ && !decodedPath.isEmpty()) {
        auto res = iconCache_->resolveOrExtractIcon(decodedPath.toUtf8().toStdString());
        if (res) {
            QImage loaded;
            if (loaded.load(QString::fromStdWString(res.value().pngPath.wstring()), "PNG") && !loaded.isNull()) {
                result = loaded.scaled(targetPx, targetPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
        }
    }

    if (result.isNull()) {
        result = makeFallbackIcon(targetPx);
    }

    {
        QMutexLocker lock(&cacheMutex_);
        memoryCache_.insert(cacheKey, new QImage(result));
    }

    if (size != nullptr) {
        *size = result.size();
    }
    return result;
}

} // namespace lcc::app
