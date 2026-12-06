#pragma once

#include "StorageAnalyzerService.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace lcc::app {

/// Layer 2 ViewModel for StorageTab.qml (LCC-019).
/// Runs NTFS-safe storage scans off the UI thread on std::jthread,
/// marshals coalesced progress snapshots via Qt::QueuedConnection,
/// and provides Drill-Down navigation and Explorer reveal.
class StorageAnalyzerViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList volumes READ volumes NOTIFY volumesChanged)
    Q_PROPERTY(QString selectedRootPath READ selectedRootPath WRITE setSelectedRootPath NOTIFY selectedRootPathChanged)
    Q_PROPERTY(QString currentPath READ currentPath NOTIFY navigationChanged)
    Q_PROPERTY(QVariantList breadcrumbs READ breadcrumbs NOTIFY navigationChanged)
    Q_PROPERTY(QVariantList currentItems READ currentItems NOTIFY navigationChanged)
    Q_PROPERTY(bool canNavigateUp READ canNavigateUp NOTIFY navigationChanged)

    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool hasResult READ hasResult NOTIFY resultChanged)
    Q_PROPERTY(QString totalSizeFormatted READ totalSizeFormatted NOTIFY resultChanged)
    Q_PROPERTY(qulonglong totalFiles READ totalFiles NOTIFY resultChanged)
    Q_PROPERTY(qulonglong totalDirectories READ totalDirectories NOTIFY resultChanged)
    Q_PROPERTY(qulonglong skippedReparseCount READ skippedReparseCount NOTIFY resultChanged)
    Q_PROPERTY(qulonglong skippedPlaceholderCount READ skippedPlaceholderCount NOTIFY resultChanged)
    Q_PROPERTY(qulonglong accessDeniedCount READ accessDeniedCount NOTIFY resultChanged)
    Q_PROPERTY(qulonglong elapsedMs READ elapsedMs NOTIFY resultChanged)

    Q_PROPERTY(qulonglong progressFiles READ progressFiles NOTIFY progressChanged)
    Q_PROPERTY(qulonglong progressDirectories READ progressDirectories NOTIFY progressChanged)
    Q_PROPERTY(QString progressFormattedBytes READ progressFormattedBytes NOTIFY progressChanged)
    Q_PROPERTY(QString progressCurrentPath READ progressCurrentPath NOTIFY progressChanged)

    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    explicit StorageAnalyzerViewModel(
        std::shared_ptr<optimizer::StorageAnalyzerService> service,
        QObject* parent = nullptr);

    ~StorageAnalyzerViewModel() override;

    StorageAnalyzerViewModel(const StorageAnalyzerViewModel&) = delete;
    StorageAnalyzerViewModel& operator=(const StorageAnalyzerViewModel&) = delete;

    void shutdown();

    Q_INVOKABLE void refreshVolumes();
    Q_INVOKABLE void startScan(const QString& rootPath);
    Q_INVOKABLE void cancelScan();
    Q_INVOKABLE void drillDown(const QString& targetPath);
    Q_INVOKABLE void navigateUp();
    Q_INVOKABLE void openInExplorer(const QString& targetPath);

    /// Synchronous scan helper for deterministic unit/QML tests.
    void scanSync(const QString& rootPath);

    [[nodiscard]] QVariantList volumes() const { return volumes_; }
    [[nodiscard]] QString selectedRootPath() const { return selectedRootPath_; }
    void setSelectedRootPath(const QString& path);

    [[nodiscard]] QString currentPath() const { return currentPath_; }
    [[nodiscard]] QVariantList breadcrumbs() const { return breadcrumbs_; }
    [[nodiscard]] QVariantList currentItems() const { return currentItems_; }
    [[nodiscard]] bool canNavigateUp() const noexcept { return breadcrumbs_.size() > 1; }

    [[nodiscard]] bool scanning() const noexcept { return scanning_; }
    [[nodiscard]] bool hasResult() const noexcept { return report_.has_value(); }
    [[nodiscard]] QString totalSizeFormatted() const { return totalSizeFormatted_; }
    [[nodiscard]] qulonglong totalFiles() const noexcept { return totalFiles_; }
    [[nodiscard]] qulonglong totalDirectories() const noexcept { return totalDirectories_; }
    [[nodiscard]] qulonglong skippedReparseCount() const noexcept { return skippedReparseCount_; }
    [[nodiscard]] qulonglong skippedPlaceholderCount() const noexcept { return skippedPlaceholderCount_; }
    [[nodiscard]] qulonglong accessDeniedCount() const noexcept { return accessDeniedCount_; }
    [[nodiscard]] qulonglong elapsedMs() const noexcept { return elapsedMs_; }

    [[nodiscard]] qulonglong progressFiles() const noexcept { return progressFiles_; }
    [[nodiscard]] qulonglong progressDirectories() const noexcept { return progressDirectories_; }
    [[nodiscard]] QString progressFormattedBytes() const { return progressFormattedBytes_; }
    [[nodiscard]] QString progressCurrentPath() const { return progressCurrentPath_; }

    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

signals:
    void volumesChanged();
    void selectedRootPathChanged();
    void navigationChanged();
    void scanningChanged();
    void resultChanged();
    void progressChanged();
    void statusChanged();

private:
    void applyReport(optimizer::StorageScanReport report);
    void applyScanError(const Error& err);
    void rebuildCurrentView();
    void flushCoalescedProgress();
    void setStatus(QString message, bool isError);
    void joinWorker();

    std::shared_ptr<optimizer::StorageAnalyzerService> service_;
    std::optional<optimizer::StorageScanReport> report_;

    QVariantList volumes_;
    QString selectedRootPath_;
    QString currentPath_;
    QVariantList breadcrumbs_;
    QVariantList currentItems_;

    bool scanning_{false};
    QString totalSizeFormatted_{QStringLiteral("0 B")};
    qulonglong totalFiles_{0};
    qulonglong totalDirectories_{0};
    qulonglong skippedReparseCount_{0};
    qulonglong skippedPlaceholderCount_{0};
    qulonglong accessDeniedCount_{0};
    qulonglong elapsedMs_{0};

    qulonglong progressFiles_{0};
    qulonglong progressDirectories_{0};
    QString progressFormattedBytes_{QStringLiteral("0 B")};
    QString progressCurrentPath_;

    QString statusMessage_;
    bool statusIsError_{false};

    mutable std::mutex progressMutex_;
    optimizer::StorageScanProgress latestProgress_;
    std::atomic<bool> pendingProgressUpdate_{false};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread worker_;
    bool shutDown_{false};
};

} // namespace lcc::app
