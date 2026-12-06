#pragma once

#include "CustomCommandsProvider.hpp"
#include "LauncherService.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace lcc::app {

/// Layer 2 ViewModel for pre-warmed LauncherWindow.qml and CustomCommandsSection.qml (LCC-022).
///
/// Guarantees:
/// - Zero disk I/O during openLauncher()/setQuery() so palette opens in < 50 ms and search runs in < 15 ms.
/// - Auto-resets query and selection index on open/close.
/// - Executes items off the UI thread on std::jthread (never blocks Qt event loop).
/// - Exposes global hotkey rebinding (`Ctrl+Shift+Space` default, `Ctrl+K` in-window) and Custom Commands CRUD.
class LauncherViewModel final : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool open READ isOpen NOTIFY openChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(int selectedIndex READ selectedIndex WRITE setSelectedIndex NOTIFY selectedIndexChanged)
    Q_PROPERTY(int indexedCount READ indexedCount NOTIFY indexStatsChanged)
    Q_PROPERTY(bool indexing READ indexing NOTIFY indexStatsChanged)
    Q_PROPERTY(double lastOpenLatencyMs READ lastOpenLatencyMs NOTIFY openChanged)

    Q_PROPERTY(QString activeGlobalHotkey READ activeGlobalHotkey NOTIFY hotkeyChanged)
    Q_PROPERTY(QString inWindowShortcut READ inWindowShortcut CONSTANT)
    Q_PROPERTY(QVariantList customCommands READ customCommands NOTIFY customCommandsChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    LauncherViewModel(
        std::shared_ptr<launcher::LauncherService> service,
        std::shared_ptr<launcher::CustomCommandsProvider> customCommandsProvider = nullptr,
        QObject* parent = nullptr);

    ~LauncherViewModel() override;

    LauncherViewModel(const LauncherViewModel&) = delete;
    LauncherViewModel& operator=(const LauncherViewModel&) = delete;

    void shutdown();

    /// Binds global hotkey on LauncherService and marshals WM_HOTKEY callbacks to toggleLauncher().
    Q_INVOKABLE bool bindGlobalHotkey(const QString& hotkeySpec);

    Q_INVOKABLE void openLauncher();
    Q_INVOKABLE void closeLauncher();
    Q_INVOKABLE void toggleLauncher();

    Q_INVOKABLE void moveSelectionUp();
    Q_INVOKABLE void moveSelectionDown();
    Q_INVOKABLE void cycleNext();
    Q_INVOKABLE void executeSelected(bool runElevated = false);
    Q_INVOKABLE void executeByIndex(int index, bool runElevated = false);
    Q_INVOKABLE void executeItemById(const QString& itemId, bool runElevated = false);
    Q_INVOKABLE void executeCustomCommand(const QString& id, bool runElevated = false);
    Q_INVOKABLE QVariantList quickSearch(const QString& query, int maxResults = 8) const;
    Q_INVOKABLE void refreshIndex();

    // Custom commands management (Settings -> CustomCommandsSection.qml)
    Q_INVOKABLE bool saveCustomCommand(
        const QString& id,
        const QString& title,
        const QString& description,
        const QString& executablePath,
        const QString& arguments,
        bool supportsElevation);
    Q_INVOKABLE bool deleteCustomCommand(const QString& id);
    Q_INVOKABLE void reloadCustomCommands();

    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] QString query() const { return query_; }
    void setQuery(const QString& query);

    [[nodiscard]] QVariantList results() const { return results_; }
    [[nodiscard]] int selectedIndex() const noexcept { return selectedIndex_; }
    void setSelectedIndex(int index);

    [[nodiscard]] int indexedCount() const noexcept { return indexedCount_; }
    [[nodiscard]] bool indexing() const noexcept { return indexing_; }
    [[nodiscard]] double lastOpenLatencyMs() const noexcept { return lastOpenLatencyMs_; }

    [[nodiscard]] QString activeGlobalHotkey() const { return activeGlobalHotkey_; }
    [[nodiscard]] QString inWindowShortcut() const;
    [[nodiscard]] QVariantList customCommands() const { return customCommands_; }
    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

signals:
    void openChanged();
    void queryChanged();
    void resultsChanged();
    void selectedIndexChanged();
    void indexStatsChanged();
    void hotkeyChanged();
    void customCommandsChanged();
    void statusChanged();
    void launcherActivated();

private:
    void runSearchImmediate();
    void rebuildCustomCommandsVariant();
    void setStatus(QString msg, bool isError);
    void joinExecWorker();

    std::shared_ptr<launcher::LauncherService> service_;
    std::shared_ptr<launcher::CustomCommandsProvider> customCommandsProvider_;

    bool open_{false};
    QString query_;
    std::vector<launcher::RankedLauncherItem> lastRanked_;
    QVariantList results_;
    int selectedIndex_{0};
    int indexedCount_{0};
    bool indexing_{false};
    double lastOpenLatencyMs_{0.0};

    QString activeGlobalHotkey_{QStringLiteral("Ctrl+Shift+Space")};
    QVariantList customCommands_;
    QString statusMessage_;
    bool statusIsError_{false};

    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::jthread execWorker_;
    bool shutDown_{false};
};

} // namespace lcc::app
