#include "LauncherViewModel.hpp"

#include <QMetaObject>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <utility>

namespace lcc::app {

namespace {

QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QString kindLabelFor(LauncherItemKind kind) {
    switch (kind) {
        case LauncherItemKind::Application: return QStringLiteral("App");
        case LauncherItemKind::File: return QStringLiteral("File");
        case LauncherItemKind::LccCommand: return QStringLiteral("Command");
        case LauncherItemKind::CustomCommand: return QStringLiteral("Custom");
    }
    return QStringLiteral("App");
}

QString kindIdFor(LauncherItemKind kind) {
    switch (kind) {
        case LauncherItemKind::Application: return QStringLiteral("app");
        case LauncherItemKind::File: return QStringLiteral("file");
        case LauncherItemKind::LccCommand: return QStringLiteral("lcc_command");
        case LauncherItemKind::CustomCommand: return QStringLiteral("custom_command");
    }
    return QStringLiteral("app");
}

QString fallbackLucideIconFor(const LauncherItem& item) {
    if (item.iconCacheKey.starts_with("lucide:")) {
        return toQString(std::string_view(item.iconCacheKey).substr(7u));
    }
    switch (item.kind) {
        case LauncherItemKind::Application: return QStringLiteral("command");
        case LauncherItemKind::File: return QStringLiteral("scroll-text");
        case LauncherItemKind::LccCommand: return QStringLiteral("zap");
        case LauncherItemKind::CustomCommand: return QStringLiteral("terminal");
    }
    return QStringLiteral("command");
}

} // namespace

LauncherViewModel::LauncherViewModel(
    std::shared_ptr<launcher::LauncherService> service,
    std::shared_ptr<launcher::CustomCommandsProvider> customCommandsProvider,
    QObject* parent)
    : QObject(parent)
    , service_(std::move(service))
    , customCommandsProvider_(std::move(customCommandsProvider)) {
    if (service_) {
        indexedCount_ = static_cast<int>(service_->indexedItemCount());
        if (const std::string active = service_->activeGlobalHotkey(); !active.empty()) {
            activeGlobalHotkey_ = toQString(active);
        }
        auto alive = alive_;
        service_->setOnIndexUpdated([this, alive](const launcher::LauncherIndexStats& stats) {
            if (!alive->load(std::memory_order_acquire)) {
                return;
            }
            const int count = static_cast<int>(stats.totalItems);
            QMetaObject::invokeMethod(
                this,
                [this, alive, count]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    indexedCount_ = count;
                    indexing_ = service_ && service_->isIndexing();
                    emit indexStatsChanged();
                    if (open_) {
                        runSearchImmediate();
                    }
                },
                Qt::QueuedConnection);
        });
    }
    rebuildCustomCommandsVariant();
}

LauncherViewModel::~LauncherViewModel() {
    shutdown();
}

void LauncherViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    if (service_) {
        service_->setOnIndexUpdated(nullptr);
    }
    joinExecWorker();
}

void LauncherViewModel::joinExecWorker() {
    if (execWorker_.joinable()) {
        execWorker_.request_stop();
        execWorker_.join();
    }
}

QString LauncherViewModel::inWindowShortcut() const {
    return toQString(launcher::LauncherService::inWindowShortcut());
}

bool LauncherViewModel::bindGlobalHotkey(const QString& hotkeySpec) {
    if (!service_) {
        setStatus(QStringLiteral("Launcher service is not available."), true);
        return false;
    }

    const QString trimmed = hotkeySpec.trimmed();
    auto alive = alive_;
    auto res = service_->bindGlobalHotkey(
        trimmed.toUtf8().toStdString(),
        [this, alive]() {
            if (!alive->load(std::memory_order_acquire)) {
                return;
            }
            QMetaObject::invokeMethod(
                this,
                [this, alive]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    toggleLauncher();
                },
                Qt::QueuedConnection);
        });

    if (!res) {
        setStatus(toQString(res.error().message), true);
        return false;
    }

    activeGlobalHotkey_ = toQString(service_->activeGlobalHotkey());
    emit hotkeyChanged();
    setStatus(QStringLiteral("Global launcher hotkey bound to %1.").arg(activeGlobalHotkey_), false);
    return true;
}

void LauncherViewModel::openLauncher() {
    const auto t0 = std::chrono::steady_clock::now();

    if (!query_.isEmpty()) {
        query_.clear();
        emit queryChanged();
    }
    runSearchImmediate();

    const double elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    lastOpenLatencyMs_ = elapsedMs;

    const bool changed = !open_;
    open_ = true;
    if (changed) {
        emit openChanged();
    } else {
        emit openChanged();
    }
    emit launcherActivated();
}

void LauncherViewModel::closeLauncher() {
    if (!open_ && query_.isEmpty()) {
        return;
    }
    open_ = false;
    if (!query_.isEmpty()) {
        query_.clear();
        emit queryChanged();
    }
    if (selectedIndex_ != 0) {
        selectedIndex_ = 0;
        emit selectedIndexChanged();
    }
    emit openChanged();
}

void LauncherViewModel::toggleLauncher() {
    if (open_) {
        closeLauncher();
    } else {
        openLauncher();
    }
}

void LauncherViewModel::setQuery(const QString& query) {
    if (query_ == query) {
        return;
    }
    query_ = query;
    emit queryChanged();
    runSearchImmediate();
}

void LauncherViewModel::setSelectedIndex(int index) {
    const int count = static_cast<int>(results_.size());
    const int clamped = (count > 0) ? std::clamp(index, 0, count - 1) : 0;
    if (selectedIndex_ == clamped) {
        return;
    }
    selectedIndex_ = clamped;
    emit selectedIndexChanged();
}

void LauncherViewModel::moveSelectionUp() {
    const int count = static_cast<int>(results_.size());
    if (count <= 0) {
        return;
    }
    setSelectedIndex((selectedIndex_ <= 0) ? (count - 1) : (selectedIndex_ - 1));
}

void LauncherViewModel::moveSelectionDown() {
    const int count = static_cast<int>(results_.size());
    if (count <= 0) {
        return;
    }
    setSelectedIndex((selectedIndex_ + 1) % count);
}

void LauncherViewModel::cycleNext() {
    moveSelectionDown();
}

void LauncherViewModel::executeSelected(bool runElevated) {
    executeByIndex(selectedIndex_, runElevated);
}

void LauncherViewModel::executeByIndex(int index, bool runElevated) {
    if (shutDown_ || !service_) {
        return;
    }
    if (index < 0 || index >= static_cast<int>(lastRanked_.size())) {
        return;
    }

    const LauncherItem chosen = lastRanked_[static_cast<size_t>(index)].item;
    const bool effectiveElevated = runElevated && chosen.supportsElevation;
    closeLauncher();

    // Built-in LCC commands execute synchronously on the UI thread (navigation, refresh)
    // while external OS launches run off the UI thread so ShellExecuteExW/UAC never block UI.
    if (chosen.kind == LauncherItemKind::LccCommand) {
        auto res = service_->executeItem(chosen.id, false);
        if (!res) {
            setStatus(toQString(res.error().message), true);
        }
        return;
    }

    joinExecWorker();
    auto svc = service_;
    auto alive = alive_;
    const std::string itemId = chosen.id;

    execWorker_ = std::jthread([this, svc = std::move(svc), alive = std::move(alive), itemId, effectiveElevated]() {
        auto res = svc->executeItem(itemId, effectiveElevated);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (!res) {
            const Error err = res.error();
            QMetaObject::invokeMethod(
                this,
                [this, alive, err]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    setStatus(toQString(err.message), err.code != ErrorCode::ElevationCancelled);
                },
                Qt::QueuedConnection);
        }
    });
}

void LauncherViewModel::executeItemById(const QString& itemId, bool runElevated) {
    if (shutDown_ || !service_ || itemId.trimmed().isEmpty()) {
        return;
    }

    const std::string idUtf8 = itemId.trimmed().toUtf8().toStdString();
    if (idUtf8.starts_with("cmd:")) {
        auto res = service_->executeItem(idUtf8, false);
        if (!res) {
            setStatus(toQString(res.error().message), true);
        }
        return;
    }

    joinExecWorker();
    auto svc = service_;
    auto alive = alive_;
    execWorker_ = std::jthread([this, svc = std::move(svc), alive = std::move(alive), idUtf8, runElevated]() {
        auto res = svc->executeItem(idUtf8, runElevated);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (!res) {
            const Error err = res.error();
            QMetaObject::invokeMethod(
                this,
                [this, alive, err]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    setStatus(toQString(err.message), err.code != ErrorCode::ElevationCancelled);
                },
                Qt::QueuedConnection);
        }
    });
}

void LauncherViewModel::executeCustomCommand(const QString& id, bool runElevated) {
    const QString trimmed = id.trimmed();
    if (shutDown_ || trimmed.isEmpty()) {
        return;
    }
    if (service_) {
        executeItemById(QStringLiteral("custom:") + trimmed, runElevated);
    }
}

QVariantList LauncherViewModel::quickSearch(const QString& query, int maxResults) const {
    QVariantList out;
    if (!service_) {
        return out;
    }
    const size_t limit = static_cast<size_t>(std::clamp(maxResults, 1, 25));
    const auto ranked = service_->search(query.toUtf8().toStdString(), limit);
    out.reserve(static_cast<qsizetype>(ranked.size()));
    for (const auto& entry : ranked) {
        const auto& item = entry.item;
        const bool isLucide = item.iconCacheKey.starts_with("lucide:") ||
                              item.kind == LauncherItemKind::LccCommand;
        QString shellIconUrl;
        if (!isLucide && !item.iconCacheKey.empty()) {
            const QByteArray encoded = QUrl::toPercentEncoding(toQString(item.iconCacheKey));
            shellIconUrl = QStringLiteral("image://launcher-icons/%1?size=24").arg(QString::fromUtf8(encoded));
        }

        QVariantMap m;
        m.insert(QStringLiteral("id"), toQString(item.id));
        m.insert(QStringLiteral("kind"), kindIdFor(item.kind));
        m.insert(QStringLiteral("kindLabel"), kindLabelFor(item.kind));
        m.insert(QStringLiteral("title"), toQString(item.title));
        m.insert(QStringLiteral("subtitle"), toQString(item.subtitle));
        m.insert(QStringLiteral("supportsElevation"), item.supportsElevation);
        m.insert(QStringLiteral("lucideIcon"), fallbackLucideIconFor(item));
        m.insert(QStringLiteral("shellIconUrl"), shellIconUrl);
        m.insert(QStringLiteral("useShellIcon"), !shellIconUrl.isEmpty());
        out.push_back(m);
    }
    return out;
}

void LauncherViewModel::refreshIndex() {
    if (!service_) {
        return;
    }
    auto res = service_->startAsyncRefresh();
    if (!res && res.error().code != ErrorCode::AlreadyRunning) {
        setStatus(toQString(res.error().message), true);
        return;
    }
    indexing_ = true;
    emit indexStatsChanged();
}

void LauncherViewModel::runSearchImmediate() {
    if (!service_) {
        lastRanked_.clear();
        results_.clear();
        selectedIndex_ = 0;
        emit resultsChanged();
        emit selectedIndexChanged();
        return;
    }

    indexedCount_ = static_cast<int>(service_->indexedItemCount());
    lastRanked_ = service_->search(query_.toUtf8().toStdString(), 15u);

    QVariantList out;
    out.reserve(static_cast<qsizetype>(lastRanked_.size()));
    for (const auto& ranked : lastRanked_) {
        const auto& item = ranked.item;
        const bool isLucide = item.iconCacheKey.starts_with("lucide:") ||
                              item.kind == LauncherItemKind::LccCommand;
        QString shellIconUrl;
        if (!isLucide && !item.iconCacheKey.empty()) {
            const QByteArray encoded = QUrl::toPercentEncoding(toQString(item.iconCacheKey));
            shellIconUrl = QStringLiteral("image://launcher-icons/%1?size=24").arg(QString::fromUtf8(encoded));
        }

        QVariantMap m;
        m.insert(QStringLiteral("id"), toQString(item.id));
        m.insert(QStringLiteral("kind"), kindIdFor(item.kind));
        m.insert(QStringLiteral("kindLabel"), kindLabelFor(item.kind));
        m.insert(QStringLiteral("title"), toQString(item.title));
        m.insert(QStringLiteral("subtitle"), toQString(item.subtitle));
        m.insert(QStringLiteral("supportsElevation"), item.supportsElevation);
        m.insert(QStringLiteral("lucideIcon"), fallbackLucideIconFor(item));
        m.insert(QStringLiteral("shellIconUrl"), shellIconUrl);
        m.insert(QStringLiteral("useShellIcon"), !shellIconUrl.isEmpty());
        out.push_back(m);
    }

    results_ = std::move(out);
    selectedIndex_ = 0;
    emit resultsChanged();
    emit selectedIndexChanged();
}

bool LauncherViewModel::saveCustomCommand(
    const QString& id,
    const QString& title,
    const QString& description,
    const QString& executablePath,
    const QString& arguments,
    bool supportsElevation) {
    if (!customCommandsProvider_) {
        setStatus(QStringLiteral("Custom commands provider is not configured."), true);
        return false;
    }

    launcher::CustomCommandEntry entry;
    entry.id = id.trimmed().toUtf8().toStdString();
    if (entry.id.empty()) {
        // Generate stable slug from title
        const std::string slugBase = title.trimmed().toLower().toUtf8().toStdString();
        for (char c : slugBase) {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                entry.id.push_back(c);
            } else if (c == ' ' || c == '-' || c == '_') {
                entry.id.push_back('-');
            }
        }
        if (entry.id.empty()) {
            entry.id = "custom-cmd";
        }
    }
    entry.title = title.trimmed().toUtf8().toStdString();
    entry.description = description.trimmed().toUtf8().toStdString();
    entry.executablePath = executablePath.trimmed().toUtf8().toStdString();
    entry.arguments = arguments.trimmed().toUtf8().toStdString();
    entry.supportsElevation = supportsElevation;

    auto res = customCommandsProvider_->upsertCommand(std::move(entry));
    if (!res) {
        setStatus(toQString(res.error().message), true);
        return false;
    }

    rebuildCustomCommandsVariant();
    refreshIndex();
    setStatus(QStringLiteral("Saved custom command '%1'.").arg(title.trimmed()), false);
    return true;
}

bool LauncherViewModel::deleteCustomCommand(const QString& id) {
    if (!customCommandsProvider_) {
        return false;
    }
    auto res = customCommandsProvider_->removeCommand(id.toUtf8().toStdString());
    if (!res) {
        setStatus(toQString(res.error().message), true);
        return false;
    }
    rebuildCustomCommandsVariant();
    refreshIndex();
    setStatus(QStringLiteral("Removed custom command."), false);
    return true;
}

void LauncherViewModel::reloadCustomCommands() {
    if (customCommandsProvider_) {
        (void)customCommandsProvider_->load();
    }
    rebuildCustomCommandsVariant();
}

void LauncherViewModel::rebuildCustomCommandsVariant() {
    QVariantList out;
    if (customCommandsProvider_) {
        const auto list = customCommandsProvider_->listCommands();
        out.reserve(static_cast<qsizetype>(list.size()));
        for (const auto& c : list) {
            QVariantMap m;
            m.insert(QStringLiteral("id"), toQString(c.id));
            m.insert(QStringLiteral("title"), toQString(c.title));
            m.insert(QStringLiteral("description"), toQString(c.description));
            m.insert(QStringLiteral("executablePath"), toQString(c.executablePath));
            m.insert(QStringLiteral("arguments"), toQString(c.arguments));
            m.insert(QStringLiteral("supportsElevation"), c.supportsElevation);
            out.push_back(m);
        }
    }
    customCommands_ = std::move(out);
    emit customCommandsChanged();
}

void LauncherViewModel::setStatus(QString msg, bool isError) {
    if (statusMessage_ == msg && statusIsError_ == isError) {
        return;
    }
    statusMessage_ = std::move(msg);
    statusIsError_ = isError;
    emit statusChanged();
}

} // namespace lcc::app
