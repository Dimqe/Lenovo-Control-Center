#pragma once

#include "CleanerService.hpp"
#include "ConfirmDialogBridge.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace lcc::app {

/// Layer 2 ViewModel for CleanerTab.qml (LCC-018 backend integrated in LCC-020).
/// Executes Safe Temp Cleaner Dry-Run scans and confirmed cleanups off the UI thread,
/// routing every mutating cleanup through ConfirmDialogBridge Diff-Preview.
class CleanerViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList categories READ categories NOTIFY categoriesChanged)
    Q_PROPERTY(bool useRecycleBin READ useRecycleBin WRITE setUseRecycleBin NOTIFY optionsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool hasDryRun READ hasDryRun NOTIFY dryRunChanged)
    Q_PROPERTY(qulonglong candidateCount READ candidateCount NOTIFY dryRunChanged)
    Q_PROPERTY(QString totalFormattedSize READ totalFormattedSize NOTIFY dryRunChanged)
    Q_PROPERTY(qulonglong skippedRecentCount READ skippedRecentCount NOTIFY dryRunChanged)
    Q_PROPERTY(qulonglong skippedReparseCount READ skippedReparseCount NOTIFY dryRunChanged)
    Q_PROPERTY(qulonglong skippedPlaceholderCount READ skippedPlaceholderCount NOTIFY dryRunChanged)
    Q_PROPERTY(QVariantList previewItems READ previewItems NOTIFY dryRunChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    explicit CleanerViewModel(
        std::shared_ptr<optimizer::CleanerService> service,
        ConfirmDialogBridge* confirmDialog = nullptr,
        QObject* parent = nullptr);

    ~CleanerViewModel() override;

    CleanerViewModel(const CleanerViewModel&) = delete;
    CleanerViewModel& operator=(const CleanerViewModel&) = delete;

    void shutdown();

    Q_INVOKABLE void setCategorySelected(const QString& categoryId, bool selected);
    Q_INVOKABLE void runDryRun();
    Q_INVOKABLE void requestClean();

    /// Deterministic synchronous Dry-Run helper for unit/QML tests.
    void runDryRunSync();

    [[nodiscard]] QVariantList categories() const { return categories_; }
    [[nodiscard]] bool useRecycleBin() const noexcept { return useRecycleBin_; }
    void setUseRecycleBin(bool enabled);

    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] bool hasDryRun() const noexcept { return lastDryRun_.has_value(); }
    [[nodiscard]] qulonglong candidateCount() const noexcept { return candidateCount_; }
    [[nodiscard]] QString totalFormattedSize() const { return totalFormattedSize_; }
    [[nodiscard]] qulonglong skippedRecentCount() const noexcept { return skippedRecentCount_; }
    [[nodiscard]] qulonglong skippedReparseCount() const noexcept { return skippedReparseCount_; }
    [[nodiscard]] qulonglong skippedPlaceholderCount() const noexcept { return skippedPlaceholderCount_; }
    [[nodiscard]] QVariantList previewItems() const { return previewItems_; }
    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

signals:
    void categoriesChanged();
    void optionsChanged();
    void busyChanged();
    void dryRunChanged();
    void statusChanged();

private:
    struct CategoryOption {
        optimizer::CleanerCategory category;
        QString id;
        QString label;
        QString description;
        bool requiresElevation{false};
        bool selected{true};
    };

    void rebuildCategoriesVariant();
    std::vector<optimizer::CleanerCategory> selectedCategories() const;
    void applyDryRunReport(optimizer::CleanerDryRunReport report);
    void executeConfirmedPlan(optimizer::CleanerDryRunReport plan, bool confirmed);
    void setStatus(QString msg, bool isError);
    void joinWorker();

    std::shared_ptr<optimizer::CleanerService> service_;
    ConfirmDialogBridge* confirmDialog_{nullptr};

    std::vector<CategoryOption> options_;
    QVariantList categories_;
    bool useRecycleBin_{true};

    std::optional<optimizer::CleanerDryRunReport> lastDryRun_;
    qulonglong candidateCount_{0};
    QString totalFormattedSize_{QStringLiteral("0 B")};
    qulonglong skippedRecentCount_{0};
    qulonglong skippedReparseCount_{0};
    qulonglong skippedPlaceholderCount_{0};
    QVariantList previewItems_;

    bool busy_{false};
    QString statusMessage_;
    bool statusIsError_{false};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread worker_;
    bool shutDown_{false};
};

} // namespace lcc::app
