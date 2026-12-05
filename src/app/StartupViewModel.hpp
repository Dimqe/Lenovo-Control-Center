#pragma once

#include "ConfirmDialogBridge.hpp"
#include "StartupService.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace lcc::app {

/// Layer 2 ViewModel for StartupTab.qml (LCC-017).
/// Scans startup entries off the UI thread, filters by search/location,
/// and routes reversible enable/disable toggles through ConfirmDialogBridge.
class StartupViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList entries READ entries NOTIFY entriesChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY entriesChanged)
    Q_PROPERTY(int enabledCount READ enabledCount NOTIFY entriesChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QString locationFilter READ locationFilter WRITE setLocationFilter NOTIFY filterChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString lastStatusMessage READ lastStatusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(bool lastStatusIsError READ lastStatusIsError NOTIFY statusMessageChanged)

public:
    explicit StartupViewModel(
        std::shared_ptr<optimizer::StartupService> service,
        ConfirmDialogBridge* confirmDialog = nullptr,
        QObject* parent = nullptr);

    ~StartupViewModel() override;

    StartupViewModel(const StartupViewModel&) = delete;
    StartupViewModel& operator=(const StartupViewModel&) = delete;

    void shutdown();

    Q_INVOKABLE void refresh();
    void refreshSync();

    Q_INVOKABLE void requestToggleEntry(const QString& entryId, bool targetEnabled);

    [[nodiscard]] QVariantList entries() const { return filteredEntries_; }
    [[nodiscard]] int totalCount() const noexcept { return static_cast<int>(allEntries_.size()); }
    [[nodiscard]] int enabledCount() const noexcept { return enabledCount_; }
    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);

    [[nodiscard]] QString locationFilter() const { return locationFilter_; }
    void setLocationFilter(const QString& filter);

    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] QString lastStatusMessage() const { return lastStatusMessage_; }
    [[nodiscard]] bool lastStatusIsError() const noexcept { return lastStatusIsError_; }

    [[nodiscard]] static QString locationLabel(optimizer::StartupLocation loc);
    [[nodiscard]] static QString locationCategory(optimizer::StartupLocation loc);

signals:
    void entriesChanged();
    void filterChanged();
    void busyChanged();
    void statusMessageChanged();

private:
    void applyEntries(std::vector<optimizer::StartupEntry> nextEntries);
    void rebuildFilteredList();
    void executeToggle(optimizer::StartupEntry entry, bool targetEnabled);
    void setStatusMessage(QString msg, bool isError);
    void joinWorker();

    std::shared_ptr<optimizer::StartupService> service_;
    ConfirmDialogBridge* confirmDialog_{nullptr};

    std::vector<optimizer::StartupEntry> allEntries_;
    QVariantList filteredEntries_;
    int enabledCount_{0};

    QString searchQuery_;
    QString locationFilter_{QStringLiteral("all")};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::atomic<bool> scanInFlight_{false};
    std::thread worker_;
    bool shutDown_{false};
    bool busy_{false};

    QString lastStatusMessage_;
    bool lastStatusIsError_{false};
};

} // namespace lcc::app
