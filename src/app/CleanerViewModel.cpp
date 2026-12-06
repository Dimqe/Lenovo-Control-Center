#include "CleanerViewModel.hpp"
#include "StorageAnalyzerService.hpp"

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace lcc::app {

namespace {

QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QString riskToString(ActionRiskLevel level) {
    switch (level) {
        case ActionRiskLevel::Safe: return QStringLiteral("safe");
        case ActionRiskLevel::Caution: return QStringLiteral("caution");
        case ActionRiskLevel::Destructive: return QStringLiteral("destructive");
    }
    return QStringLiteral("caution");
}

} // namespace

CleanerViewModel::CleanerViewModel(
    std::shared_ptr<optimizer::CleanerService> service,
    ConfirmDialogBridge* confirmDialog,
    QObject* parent)
    : QObject(parent)
    , service_(std::move(service))
    , confirmDialog_(confirmDialog) {
    options_ = {
        {optimizer::CleanerCategory::UserTemp, QStringLiteral("user_temp"),
         QStringLiteral("User Temporary Files"), QStringLiteral("%TEMP% files older than 24 hours"), false, true},
        {optimizer::CleanerCategory::DirectXShaderCache, QStringLiteral("dx_shader_cache"),
         QStringLiteral("DirectX Shader Cache"), QStringLiteral("LocalAppData\\D3DSCache compiled shader blobs"), false, true},
        {optimizer::CleanerCategory::ThumbnailCache, QStringLiteral("thumbnail_cache"),
         QStringLiteral("Explorer Thumbnail Cache"), QStringLiteral("Allowlisted thumbcache_*.db and iconcache_*.db"), false, true},
        {optimizer::CleanerCategory::WerDumps, QStringLiteral("wer_dumps"),
         QStringLiteral("Windows Error Reporting Dumps"), QStringLiteral("Archived local WER crash reports"), false, true},
        {optimizer::CleanerCategory::WindowsTemp, QStringLiteral("windows_temp"),
         QStringLiteral("System Windows Temp (UAC)"), QStringLiteral("%SystemRoot%\\Temp via elevated legion-helper.exe"), true, false},
    };
    rebuildCategoriesVariant();
}

CleanerViewModel::~CleanerViewModel() {
    shutdown();
}

void CleanerViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    joinWorker();
}

void CleanerViewModel::joinWorker() {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void CleanerViewModel::rebuildCategoriesVariant() {
    QVariantList list;
    list.reserve(static_cast<qsizetype>(options_.size()));
    for (const auto& opt : options_) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), opt.id);
        m.insert(QStringLiteral("label"), opt.label);
        m.insert(QStringLiteral("description"), opt.description);
        m.insert(QStringLiteral("requiresElevation"), opt.requiresElevation);
        m.insert(QStringLiteral("selected"), opt.selected);
        list.push_back(m);
    }
    categories_ = std::move(list);
    emit categoriesChanged();
}

std::vector<optimizer::CleanerCategory> CleanerViewModel::selectedCategories() const {
    std::vector<optimizer::CleanerCategory> out;
    for (const auto& opt : options_) {
        if (opt.selected) {
            out.push_back(opt.category);
        }
    }
    return out;
}

void CleanerViewModel::setCategorySelected(const QString& categoryId, bool selected) {
    for (auto& opt : options_) {
        if (opt.id == categoryId) {
            if (opt.selected != selected) {
                opt.selected = selected;
                lastDryRun_.reset();
                previewItems_.clear();
                candidateCount_ = 0;
                totalFormattedSize_ = QStringLiteral("0 B");
                rebuildCategoriesVariant();
                emit dryRunChanged();
            }
            return;
        }
    }
}

void CleanerViewModel::setUseRecycleBin(bool enabled) {
    if (useRecycleBin_ == enabled) {
        return;
    }
    useRecycleBin_ = enabled;
    lastDryRun_.reset();
    emit optionsChanged();
    emit dryRunChanged();
}

void CleanerViewModel::runDryRun() {
    if (shutDown_ || !service_ || busy_) {
        return;
    }
    const auto cats = selectedCategories();
    if (cats.empty()) {
        setStatus(QStringLiteral("Select at least one cleaner category before scanning."), true);
        return;
    }

    joinWorker();
    busy_ = true;
    emit busyChanged();
    setStatus(QStringLiteral("Running safe Dry-Run scan..."), false);

    auto svc = service_;
    auto alive = alive_;
    const bool recycle = useRecycleBin_;

    worker_ = std::jthread([this, svc = std::move(svc), alive = std::move(alive), cats, recycle](
                               std::stop_token stopToken) {
        auto res = svc->dryRun(cats, optimizer::CleanerService::kMinAgeHoursFloor, recycle, stopToken);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (res) {
            auto reportPtr = std::make_shared<optimizer::CleanerDryRunReport>(std::move(res).value());
            QMetaObject::invokeMethod(
                this,
                [this, alive, reportPtr = std::move(reportPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    busy_ = false;
                    emit busyChanged();
                    applyDryRunReport(std::move(*reportPtr));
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
                    busy_ = false;
                    emit busyChanged();
                    setStatus(toQString(err.message), true);
                },
                Qt::QueuedConnection);
        }
    });
}

void CleanerViewModel::runDryRunSync() {
    if (shutDown_ || !service_) {
        return;
    }
    const auto cats = selectedCategories();
    if (cats.empty()) {
        setStatus(QStringLiteral("Select at least one cleaner category before scanning."), true);
        return;
    }
    auto res = service_->dryRun(cats, optimizer::CleanerService::kMinAgeHoursFloor, useRecycleBin_);
    if (res) {
        applyDryRunReport(std::move(res).value());
    } else {
        setStatus(toQString(res.error().message), true);
    }
}

void CleanerViewModel::applyDryRunReport(optimizer::CleanerDryRunReport report) {
    candidateCount_ = static_cast<qulonglong>(report.candidates.size());
    totalFormattedSize_ = toQString(optimizer::formatByteSize(report.totalBytes));
    skippedRecentCount_ = static_cast<qulonglong>(report.skippedRecentCount);
    skippedReparseCount_ = static_cast<qulonglong>(report.skippedReparseCount);
    skippedPlaceholderCount_ = static_cast<qulonglong>(report.skippedPlaceholderCount);

    QVariantList items;
    const size_t limit = std::min<size_t>(report.candidates.size(), 100u);
    items.reserve(static_cast<qsizetype>(limit));
    for (size_t i = 0; i < limit; ++i) {
        const auto& c = report.candidates[i];
        QVariantMap m;
        m.insert(QStringLiteral("fileName"), toQString(c.fileName));
        m.insert(QStringLiteral("canonicalPath"), toQString(c.canonicalPath));
        m.insert(QStringLiteral("category"), toQString(optimizer::cleanerCategoryToString(c.category)));
        m.insert(QStringLiteral("formattedSize"), toQString(optimizer::formatByteSize(c.sizeBytes)));
        items.push_back(m);
    }
    previewItems_ = std::move(items);
    lastDryRun_ = std::move(report);
    emit dryRunChanged();

    setStatus(
        QStringLiteral("Dry-Run complete: %1 eligible files (%2). No files were modified.")
            .arg(candidateCount_)
            .arg(totalFormattedSize_),
        false);
}

void CleanerViewModel::requestClean() {
    if (shutDown_ || !service_ || busy_) {
        return;
    }
    if (!lastDryRun_.has_value()) {
        setStatus(QStringLiteral("Run Dry-Run Preview first before cleaning."), true);
        return;
    }
    if (lastDryRun_->candidates.empty() && !lastDryRun_->requiresElevation) {
        setStatus(QStringLiteral("No eligible files older than 24 hours to clean."), false);
        return;
    }

    optimizer::CleanerDryRunReport plan = *lastDryRun_;
    if (confirmDialog_ == nullptr) {
        executeConfirmedPlan(std::move(plan), true);
        return;
    }

    ConfirmDialogRequest req;
    req.title = toQString(plan.preview.title);
    req.description = toQString(plan.preview.summary);
    req.riskLevel = riskToString(plan.preview.risk);
    req.requiresElevation = plan.preview.requiresElevation;
    req.reversible = plan.preview.reversible;
    req.requireIrreversibleAck = !plan.preview.reversible;
    req.targetSummary = QStringLiteral("%1 files (%2)")
        .arg(plan.candidates.size())
        .arg(toQString(optimizer::formatByteSize(plan.totalBytes)));
    req.confirmText = plan.useRecycleBin
        ? QStringLiteral("Move to Recycle Bin")
        : QStringLiteral("Delete Permanently");

    for (const auto& d : plan.preview.diffs) {
        QVariantMap row;
        row.insert(QStringLiteral("target"), toQString(d.target));
        row.insert(QStringLiteral("oldValue"), toQString(d.oldValue));
        row.insert(QStringLiteral("newValue"), toQString(d.newValue));
        req.diffItems.push_back(row);
    }

    auto alive = alive_;
    req.onResolved = [this, alive, plan = std::move(plan)](bool confirmed) mutable {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        executeConfirmedPlan(std::move(plan), confirmed);
    };

    if (!confirmDialog_->requestConfirmation(std::move(req))) {
        setStatus(QStringLiteral("Another confirmation dialog is already open."), true);
    }
}

void CleanerViewModel::executeConfirmedPlan(optimizer::CleanerDryRunReport plan, bool confirmed) {
    if (shutDown_ || !service_) {
        return;
    }

    lastDryRun_.reset();
    previewItems_.clear();
    candidateCount_ = 0;
    totalFormattedSize_ = QStringLiteral("0 B");
    emit dryRunChanged();

    joinWorker();
    busy_ = true;
    emit busyChanged();

    auto svc = service_;
    auto alive = alive_;

    worker_ = std::jthread([this, svc = std::move(svc), alive = std::move(alive), plan = std::move(plan), confirmed](
                               std::stop_token stopToken) {
        auto res = svc->execute(plan, confirmed, stopToken);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (res) {
            const auto summary = res.value();
            QMetaObject::invokeMethod(
                this,
                [this, alive, summary]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    busy_ = false;
                    emit busyChanged();
                    QString msg = QStringLiteral("Cleaned %1 files (%2).")
                        .arg(summary.deletedCount)
                        .arg(toQString(optimizer::formatByteSize(summary.deletedBytes)));
                    if (summary.partialSuccess) {
                        msg += QStringLiteral(" %1 locked files were safely skipped.")
                            .arg(summary.lockedSkippedCount);
                    }
                    setStatus(msg, false);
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
                    busy_ = false;
                    emit busyChanged();
                    setStatus(toQString(err.message), err.code != ErrorCode::Cancelled);
                },
                Qt::QueuedConnection);
        }
    });
}

void CleanerViewModel::setStatus(QString msg, bool isError) {
    if (statusMessage_ == msg && statusIsError_ == isError) {
        return;
    }
    statusMessage_ = std::move(msg);
    statusIsError_ = isError;
    emit statusChanged();
}

} // namespace lcc::app
