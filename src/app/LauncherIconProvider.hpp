#pragma once

#include "ShellIconCache.hpp"

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

#include <memory>

namespace lcc::app {

/// Layer 2 QQuickImageProvider backed by ShellIconCache (LCC-021) with an in-memory QCache.
/// Registered as `image://launcher-icons/<percentEncodedPath>?size=<px>&dpr=<dpr>`.
/// Uses ForceAsynchronousImageLoading so disk/shell icon extraction never blocks the UI thread.
class LauncherIconProvider final : public QQuickImageProvider {
public:
    explicit LauncherIconProvider(
        std::shared_ptr<platform::win32::ShellIconCache> iconCache = nullptr);

    ~LauncherIconProvider() override = default;

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

private:
    std::shared_ptr<platform::win32::ShellIconCache> iconCache_;
    QMutex cacheMutex_;
    QCache<QString, QImage> memoryCache_;
};

} // namespace lcc::app
