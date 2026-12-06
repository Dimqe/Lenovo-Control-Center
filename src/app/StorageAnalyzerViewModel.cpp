#include "StorageAnalyzerViewModel.hpp"

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lcc::app {

namespace {

QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QVariantMap nodeToVariantMap(const optimizer::StorageNode& node) {
    QVariantMap m;
    m.insert(QStringLiteral("name"), toQString(node.name));
    m.insert(QStringLiteral("fullPath"), toQString(node.fullPath));
    m.insert(QStringLiteral("isDirectory"), node.kind == optimizer::StorageEntryKind::Directory);
    m.insert(QStringLiteral("sizeBytes"), static_cast<qulonglong>(node.sizeBytes));
    m.insert(QStringLiteral("formattedSize"), toQString(optimizer::formatByteSize(node.sizeBytes)));
    m.insert(QStringLiteral("percentOfParent"), std::round(node.percentOfParent * 10.0) / 10.0);
    m.insert(QStringLiteral("fileCount"), static_cast<qulonglong>(node.fileCount));
    m.insert(QStringLiteral("directoryCount"), static_cast<qulonglong>(node.directoryCount));
    return m;
}

} // namespace

StorageAnalyzerViewModel::StorageAnalyzerViewModel(
    std::shared_ptr<optimizer::StorageAnalyzerService> service,
    QObject* parent)
    : QObject(parent)
    , service_(std::move(service)) {}

StorageAnalyzerViewModel::~StorageAnalyzerViewModel() {
    shutdown();
}

void StorageAnalyzerViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    if (service_) {
        service_->cancelScan();
    }
    joinWorker();
}

void StorageAnalyzerViewModel::joinWorker() {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void StorageAnalyzerViewModel::setSelectedRootPath(const QString& path) {
    if (selectedRootPath_ == path) {
        return;
    }
    selectedRootPath_ = path;
    emit selectedRootPathChanged();
}

void StorageAnalyzerViewModel::refreshVolumes() {
    if (!service_) {
        return;
    }
    auto res = service_->listVolumes();
    if (!res) {
        setStatus(toQString(res.error().message), true);
        return;
    }

    QVariantList list;
    list.reserve(static_cast<qsizetype>(res.value().size()));
    for (const auto& vol : res.value()) {
        const double usedPct = (vol.totalBytes > 0)
            ? std::clamp((static_cast<double>(vol.usedBytes) * 100.0) / static_cast<double>(vol.totalBytes), 0.0, 100.0)
            : 0.0;
        const QString root = toQString(vol.rootPath);
        const QString label = toQString(vol.label);
        const QString display = label.isEmpty()
            ? root
            : QStringLiteral("%1 (%2)").arg(root, label);

        QVariantMap m;
        m.insert(QStringLiteral("rootPath"), root);
        m.insert(QStringLiteral("label"), label);
        m.insert(QStringLiteral("displayLabel"), display);
        m.insert(QStringLiteral("fileSystem"), toQString(vol.fileSystem));
        m.insert(QStringLiteral("totalBytes"), static_cast<qulonglong>(vol.totalBytes));
        m.insert(QStringLiteral("usedBytes"), static_cast<qulonglong>(vol.usedBytes));
        m.insert(QStringLiteral("freeBytes"), static_cast<qulonglong>(vol.freeBytes));
        m.insert(QStringLiteral("usedPercent"), std::round(usedPct * 10.0) / 10.0);
        m.insert(QStringLiteral("totalFormatted"), toQString(optimizer::formatByteSize(vol.totalBytes)));
        m.insert(QStringLiteral("freeFormatted"), toQString(optimizer::formatByteSize(vol.freeBytes)));
        list.push_back(m);
    }

    volumes_ = std::move(list);
    emit volumesChanged();

    if (selectedRootPath_.isEmpty() && !volumes_.isEmpty()) {
        setSelectedRootPath(volumes_.first().toMap().value(QStringLiteral("rootPath")).toString());
    }
}

void StorageAnalyzerViewModel::startScan(const QString& rootPath) {
    if (shutDown_ || !service_) {
        return;
    }

    const QString trimmed = rootPath.trimmed();
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Please select a drive or enter a folder path to scan."), true);
        return;
    }

    if (scanning_ || service_->isScanning()) {
        setStatus(QStringLiteral("A storage scan is already in progress."), true);
        return;
    }

    joinWorker();

    setSelectedRootPath(trimmed);
    scanning_ = true;
    progressFiles_ = 0;
    progressDirectories_ = 0;
    progressFormattedBytes_ = QStringLiteral("0 B");
    progressCurrentPath_ = trimmed;
    emit scanningChanged();
    emit progressChanged();
    setStatus(QStringLiteral("Scanning %1...").arg(trimmed), false);

    const std::string rootUtf8 = trimmed.toUtf8().toStdString();
    auto service = service_;
    auto alive = alive_;

    worker_ = std::jthread([this, service = std::move(service), alive = std::move(alive), rootUtf8](
                               std::stop_token threadStop) {
        auto progressCb = [this, alive](const optimizer::StorageScanProgress& progress) {
            if (!alive->load(std::memory_order_acquire)) {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(progressMutex_);
                latestProgress_ = progress;
            }
            if (!pendingProgressUpdate_.exchange(true, std::memory_order_acq_rel)) {
                QMetaObject::invokeMethod(
                    this,
                    [this, alive]() {
                        if (!alive->load(std::memory_order_acquire)) {
                            return;
                        }
                        flushCoalescedProgress();
                    },
                    Qt::QueuedConnection);
            }
        };

        auto res = service->scan(rootUtf8, optimizer::StorageScanOptions{}, threadStop, std::move(progressCb));
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }

        if (res) {
            auto reportPtr = std::make_shared<optimizer::StorageScanReport>(std::move(res).value());
            QMetaObject::invokeMethod(
                this,
                [this, alive, reportPtr = std::move(reportPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    scanning_ = false;
                    emit scanningChanged();
                    applyReport(std::move(*reportPtr));
                },
                Qt::QueuedConnection);
        } else {
            const Error err = res.error();
            QMetaObject::invokeMethod(
                this,
                [this, alive, err]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    scanning_ = false;
                    emit scanningChanged();
                    applyScanError(err);
                },
                Qt::QueuedConnection);
        }
    });
}

void StorageAnalyzerViewModel::scanSync(const QString& rootPath) {
    if (shutDown_ || !service_) {
        return;
    }
    const QString trimmed = rootPath.trimmed();
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Please select a drive or enter a folder path to scan."), true);
        return;
    }
    setSelectedRootPath(trimmed);
    auto res = service_->scan(trimmed.toUtf8().toStdString());
    if (res) {
        applyReport(std::move(res).value());
    } else {
        applyScanError(res.error());
    }
}

void StorageAnalyzerViewModel::cancelScan() {
    if (service_) {
        service_->cancelScan();
    }
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void StorageAnalyzerViewModel::drillDown(const QString& targetPath) {
    if (!report_.has_value()) {
        return;
    }
    const std::string targetUtf8 = targetPath.toUtf8().toStdString();
    const optimizer::StorageNode* node = optimizer::findStorageNodeByPath(report_->root, targetUtf8);
    if (node == nullptr || node->kind != optimizer::StorageEntryKind::Directory) {
        return;
    }
    currentPath_ = toQString(node->fullPath);
    rebuildCurrentView();
}

void StorageAnalyzerViewModel::navigateUp() {
    if (breadcrumbs_.size() <= 1) {
        return;
    }
    const QVariantMap parentCrumb = breadcrumbs_.at(breadcrumbs_.size() - 2).toMap();
    drillDown(parentCrumb.value(QStringLiteral("fullPath")).toString());
}

void StorageAnalyzerViewModel::openInExplorer(const QString& targetPath) {
    if (!service_) {
        return;
    }
    const QString trimmed = targetPath.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    auto res = service_->openInExplorer(trimmed.toUtf8().toStdString());
    if (!res) {
        setStatus(toQString(res.error().message), true);
    }
}

void StorageAnalyzerViewModel::applyReport(optimizer::StorageScanReport report) {
    totalSizeFormatted_ = toQString(optimizer::formatByteSize(report.stats.totalBytes));
    totalFiles_ = static_cast<qulonglong>(report.stats.totalFiles);
    totalDirectories_ = static_cast<qulonglong>(report.stats.totalDirectories);
    skippedReparseCount_ = static_cast<qulonglong>(report.stats.skippedReparseCount);
    skippedPlaceholderCount_ = static_cast<qulonglong>(report.stats.skippedPlaceholderCount);
    accessDeniedCount_ = static_cast<qulonglong>(report.stats.accessDeniedCount);
    elapsedMs_ = static_cast<qulonglong>(report.stats.elapsedMs);

    currentPath_ = toQString(report.root.fullPath);
    report_ = std::move(report);

    emit resultChanged();
    rebuildCurrentView();
    setStatus(
        QStringLiteral("Scan complete: %1 across %2 files in %3 ms.")
            .arg(totalSizeFormatted_)
            .arg(totalFiles_)
            .arg(elapsedMs_),
        false);
}

void StorageAnalyzerViewModel::applyScanError(const Error& err) {
    if (err.code == ErrorCode::Cancelled) {
        setStatus(QStringLiteral("Storage scan cancelled."), false);
        return;
    }
    setStatus(toQString(err.message), true);
}

void StorageAnalyzerViewModel::rebuildCurrentView() {
    breadcrumbs_.clear();
    currentItems_.clear();

    if (!report_.has_value()) {
        emit navigationChanged();
        return;
    }

    const std::string currentUtf8 = currentPath_.toUtf8().toStdString();
    const optimizer::StorageNode* activeNode =
        optimizer::findStorageNodeByPath(report_->root, currentUtf8);
    if (activeNode == nullptr) {
        activeNode = &report_->root;
        currentPath_ = toQString(activeNode->fullPath);
    }

    const auto crumbs = optimizer::buildStorageBreadcrumbs(report_->root, activeNode->fullPath);
    breadcrumbs_.reserve(static_cast<qsizetype>(crumbs.size()));
    for (const auto& c : crumbs) {
        QVariantMap cm;
        cm.insert(QStringLiteral("name"), toQString(c.name));
        cm.insert(QStringLiteral("fullPath"), toQString(c.fullPath));
        breadcrumbs_.push_back(cm);
    }

    currentItems_.reserve(static_cast<qsizetype>(activeNode->children.size()));
    for (const auto& child : activeNode->children) {
        currentItems_.push_back(nodeToVariantMap(child));
    }

    emit navigationChanged();
}

void StorageAnalyzerViewModel::flushCoalescedProgress() {
    pendingProgressUpdate_.store(false, std::memory_order_release);
    optimizer::StorageScanProgress snap;
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        snap = latestProgress_;
    }
    progressFiles_ = static_cast<qulonglong>(snap.scannedFiles);
    progressDirectories_ = static_cast<qulonglong>(snap.scannedDirectories);
    progressFormattedBytes_ = toQString(optimizer::formatByteSize(snap.scannedBytes));
    progressCurrentPath_ = toQString(snap.currentPath);
    emit progressChanged();
}

void StorageAnalyzerViewModel::setStatus(QString message, bool isError) {
    if (statusMessage_ == message && statusIsError_ == isError) {
        return;
    }
    statusMessage_ = std::move(message);
    statusIsError_ = isError;
    emit statusChanged();
}

} // namespace lcc::app
