#pragma once

#include "BloatwareDetector.hpp"
#include "ConfirmDialogBridge.hpp"
#include "SettingsEngine.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace lcc::app {

/// Layer 2 ViewModel for OptimizerPage.qml, SettingsTab.qml, and BloatwareTab.qml (LCC-020).
/// Coordinates curated Windows 11 settings and Bloatware Detector off the UI thread,
/// routing all mutating operations through ConfirmDialogBridge Diff-Preview.
class OptimizerViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString activeTab READ activeTab WRITE setActiveTab NOTIFY activeTabChanged)

    // Curated Settings Tab state
    Q_PROPERTY(QVariantList settingsList READ settingsList NOTIFY settingsChanged)
    Q_PROPERTY(int settingsTotalCount READ settingsTotalCount NOTIFY settingsChanged)
    Q_PROPERTY(int settingsRecommendedCount READ settingsRecommendedCount NOTIFY settingsChanged)
    Q_PROPERTY(QString settingsCategoryFilter READ settingsCategoryFilter WRITE setSettingsCategoryFilter NOTIFY settingsFilterChanged)
    Q_PROPERTY(QString settingsSearchQuery READ settingsSearchQuery WRITE setSettingsSearchQuery NOTIFY settingsFilterChanged)
    Q_PROPERTY(bool settingsBusy READ settingsBusy NOTIFY settingsBusyChanged)
    Q_PROPERTY(QString settingsStatusMessage READ settingsStatusMessage NOTIFY settingsStatusChanged)
    Q_PROPERTY(bool settingsStatusIsError READ settingsStatusIsError NOTIFY settingsStatusChanged)

    // Bloatware Detector Tab state
    Q_PROPERTY(QVariantList bloatwareList READ bloatwareList NOTIFY bloatwareChanged)
    Q_PROPERTY(int softwareTotalCount READ softwareTotalCount NOTIFY bloatwareChanged)
    Q_PROPERTY(int bloatwareCount READ bloatwareCount NOTIFY bloatwareChanged)
    Q_PROPERTY(int optionalCount READ optionalCount NOTIFY bloatwareChanged)
    Q_PROPERTY(int protectedCount READ protectedCount NOTIFY bloatwareChanged)
    Q_PROPERTY(QString bloatwareFilter READ bloatwareFilter WRITE setBloatwareFilter NOTIFY bloatwareFilterChanged)
    Q_PROPERTY(QString bloatwareSearchQuery READ bloatwareSearchQuery WRITE setBloatwareSearchQuery NOTIFY bloatwareFilterChanged)
    Q_PROPERTY(bool bloatwareBusy READ bloatwareBusy NOTIFY bloatwareBusyChanged)
    Q_PROPERTY(QString bloatwareStatusMessage READ bloatwareStatusMessage NOTIFY bloatwareStatusChanged)
    Q_PROPERTY(bool bloatwareStatusIsError READ bloatwareStatusIsError NOTIFY bloatwareStatusChanged)

public:
    OptimizerViewModel(
        std::shared_ptr<optimizer::SettingsEngine> settingsEngine,
        std::shared_ptr<optimizer::BloatwareDetector> bloatwareDetector,
        ConfirmDialogBridge* confirmDialog = nullptr,
        QObject* parent = nullptr);

    ~OptimizerViewModel() override;

    OptimizerViewModel(const OptimizerViewModel&) = delete;
    OptimizerViewModel& operator=(const OptimizerViewModel&) = delete;

    void shutdown();

    [[nodiscard]] QString activeTab() const { return activeTab_; }
    void setActiveTab(const QString& tab);

    // Settings actions
    Q_INVOKABLE void refreshSettings();
    void refreshSettingsSync();
    Q_INVOKABLE void requestToggleSetting(const QString& settingId, bool applyRecommended);
    Q_INVOKABLE void requestApplyAllRecommended();

    [[nodiscard]] QVariantList settingsList() const { return filteredSettings_; }
    [[nodiscard]] int settingsTotalCount() const noexcept { return static_cast<int>(allSettings_.size()); }
    [[nodiscard]] int settingsRecommendedCount() const noexcept { return settingsRecommendedCount_; }
    [[nodiscard]] QString settingsCategoryFilter() const { return settingsCategoryFilter_; }
    void setSettingsCategoryFilter(const QString& filter);
    [[nodiscard]] QString settingsSearchQuery() const { return settingsSearchQuery_; }
    void setSettingsSearchQuery(const QString& query);
    [[nodiscard]] bool settingsBusy() const noexcept { return settingsBusy_; }
    [[nodiscard]] QString settingsStatusMessage() const { return settingsStatusMessage_; }
    [[nodiscard]] bool settingsStatusIsError() const noexcept { return settingsStatusIsError_; }

    // Bloatware actions
    Q_INVOKABLE void refreshBloatware();
    void refreshBloatwareSync();
    Q_INVOKABLE void requestRemoveSoftware(const QString& itemId);

    [[nodiscard]] QVariantList bloatwareList() const { return filteredBloatware_; }
    [[nodiscard]] int softwareTotalCount() const noexcept { return static_cast<int>(allSoftware_.size()); }
    [[nodiscard]] int bloatwareCount() const noexcept { return bloatwareCount_; }
    [[nodiscard]] int optionalCount() const noexcept { return optionalCount_; }
    [[nodiscard]] int protectedCount() const noexcept { return protectedCount_; }
    [[nodiscard]] QString bloatwareFilter() const { return bloatwareFilter_; }
    void setBloatwareFilter(const QString& filter);
    [[nodiscard]] QString bloatwareSearchQuery() const { return bloatwareSearchQuery_; }
    void setBloatwareSearchQuery(const QString& query);
    [[nodiscard]] bool bloatwareBusy() const noexcept { return bloatwareBusy_; }
    [[nodiscard]] QString bloatwareStatusMessage() const { return bloatwareStatusMessage_; }
    [[nodiscard]] bool bloatwareStatusIsError() const noexcept { return bloatwareStatusIsError_; }

signals:
    void activeTabChanged();
    void settingsChanged();
    void settingsFilterChanged();
    void settingsBusyChanged();
    void settingsStatusChanged();
    void bloatwareChanged();
    void bloatwareFilterChanged();
    void bloatwareBusyChanged();
    void bloatwareStatusChanged();

private:
    void applySettingsSnapshots(std::vector<optimizer::SettingSnapshot> snaps);
    void rebuildFilteredSettings();
    void presentSettingsPlan(optimizer::SettingsDryRunPlan plan);
    void executeSettingsPlan(optimizer::SettingsDryRunPlan plan, bool confirmed);
    void setSettingsStatus(QString msg, bool isError);

    void applySoftwareList(std::vector<optimizer::ClassifiedSoftwareItem> items);
    void rebuildFilteredBloatware();
    void executeRemovalPlan(optimizer::BloatwareRemovalPlan plan, bool confirmed);
    void setBloatwareStatus(QString msg, bool isError);

    void joinWorkers();

    std::shared_ptr<optimizer::SettingsEngine> settingsEngine_;
    std::shared_ptr<optimizer::BloatwareDetector> bloatwareDetector_;
    ConfirmDialogBridge* confirmDialog_{nullptr};

    QString activeTab_{QStringLiteral("startup")};

    std::vector<optimizer::SettingSnapshot> allSettings_;
    QVariantList filteredSettings_;
    int settingsRecommendedCount_{0};
    QString settingsCategoryFilter_{QStringLiteral("all")};
    QString settingsSearchQuery_;
    bool settingsBusy_{false};
    QString settingsStatusMessage_;
    bool settingsStatusIsError_{false};

    std::vector<optimizer::ClassifiedSoftwareItem> allSoftware_;
    QVariantList filteredBloatware_;
    int bloatwareCount_{0};
    int optionalCount_{0};
    int protectedCount_{0};
    QString bloatwareFilter_{QStringLiteral("all")};
    QString bloatwareSearchQuery_;
    bool bloatwareBusy_{false};
    QString bloatwareStatusMessage_;
    bool bloatwareStatusIsError_{false};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread settingsWorker_;
    std::jthread bloatwareWorker_;
    bool shutDown_{false};
};

} // namespace lcc::app
