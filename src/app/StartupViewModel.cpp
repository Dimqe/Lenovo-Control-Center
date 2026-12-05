#include "StartupViewModel.hpp"

#include <QMetaObject>
#include <QVariantMap>

#include <algorithm>

namespace lcc::app {

StartupViewModel::StartupViewModel(
    std::shared_ptr<optimizer::StartupService> service,
    ConfirmDialogBridge* confirmDialog,
    QObject* parent)
    : QObject(parent),
      service_(std::move(service)),
      confirmDialog_(confirmDialog) {}

StartupViewModel::~StartupViewModel() {
    shutdown();
}

void StartupViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    joinWorker();
}

void StartupViewModel::joinWorker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void StartupViewModel::refresh() {
    if (shutDown_ || !service_) {
        return;
    }
    bool expected = false;
    if (!scanInFlight_.compare_exchange_strong(expected, true)) {
        return;
    }

    joinWorker();
    busy_ = true;
    emit busyChanged();

    auto svc = service_;
    auto alive = alive_;
    worker_ = std::thread([this, svc = std::move(svc), alive = std::move(alive)]() {
        auto res = svc->listEntries();
        scanInFlight_.store(false, std::memory_order_release);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, res = std::move(res), alive]() mutable {
                if (!alive->load(std::memory_order_acquire)) {
                    return;
                }
                busy_ = false;
                emit busyChanged();
                if (res.hasValue()) {
                    applyEntries(std::move(res).value());
                } else {
                    setStatusMessage(QString::fromUtf8(res.error().message), true);
                }
            },
            Qt::QueuedConnection);
    });
}

void StartupViewModel::refreshSync() {
    if (shutDown_ || !service_) {
        return;
    }
    auto res = service_->listEntries();
    if (res.hasValue()) {
        applyEntries(std::move(res).value());
    } else {
        setStatusMessage(QString::fromUtf8(res.error().message), true);
    }
}

void StartupViewModel::setSearchQuery(const QString& query) {
    const QString trimmed = query.trimmed();
    if (searchQuery_ == trimmed) {
        return;
    }
    searchQuery_ = trimmed;
    rebuildFilteredList();
    emit filterChanged();
}

void StartupViewModel::setLocationFilter(const QString& filter) {
    if (locationFilter_ == filter) {
        return;
    }
    locationFilter_ = filter;
    rebuildFilteredList();
    emit filterChanged();
}

void StartupViewModel::requestToggleEntry(const QString& entryId, bool targetEnabled) {
    if (shutDown_ || !service_) {
        return;
    }
    const std::string idUtf8 = entryId.toStdString();
    auto it = std::find_if(
        allEntries_.begin(),
        allEntries_.end(),
        [&](const optimizer::StartupEntry& e) { return e.id == idUtf8; });
    if (it == allEntries_.end()) {
        setStatusMessage(QStringLiteral("Startup entry is no longer present; refresh the list."), true);
        return;
    }

    const optimizer::StartupEntry entry = *it;
    if (!entry.canToggle) {
        setStatusMessage(
            entry.readOnlyReason.empty()
                ? QStringLiteral("This startup entry is read-only.")
                : QString::fromUtf8(entry.readOnlyReason),
            true);
        return;
    }

    const QString nameQ = QString::fromUtf8(entry.entryName);
    const QString oldText = entry.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled");
    const QString newText = targetEnabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled");

    if (confirmDialog_ != nullptr) {
        ConfirmDialogRequest req;
        req.title = targetEnabled
            ? QStringLiteral("Enable Startup Item")
            : QStringLiteral("Disable Startup Item");
        req.description = QStringLiteral("Reversibly update startup approval state for ")
            + nameQ + QStringLiteral(" (") + locationLabel(entry.location) + QStringLiteral(").");
        req.riskLevel = entry.requiresElevation ? QStringLiteral("caution") : QStringLiteral("safe");
        req.requiresElevation = entry.requiresElevation;
        req.reversible = true;
        req.targetSummary = nameQ + QStringLiteral(" [") + locationLabel(entry.location) + QStringLiteral("]");
        req.confirmText = targetEnabled ? QStringLiteral("Enable") : QStringLiteral("Disable");
        req.diffItems = QVariantList{
            QVariantMap{
                {QStringLiteral("target"), QStringLiteral("Startup State")},
                {QStringLiteral("oldValue"), oldText},
                {QStringLiteral("newValue"), newText},
            }
        };
        req.onResolved = [this, entry, targetEnabled](bool confirmed) {
            if (confirmed) {
                executeToggle(entry, targetEnabled);
            }
        };
        (void)confirmDialog_->requestConfirmation(std::move(req));
    } else {
        executeToggle(entry, targetEnabled);
    }
}

void StartupViewModel::executeToggle(optimizer::StartupEntry entry, bool targetEnabled) {
    if (!service_) {
        return;
    }
    auto res = service_->setEntryEnabled(entry, targetEnabled);
    if (res.hasValue()) {
        const auto& updated = res.value();
        for (auto& existing : allEntries_) {
            if (existing.id == updated.id) {
                existing = updated;
                break;
            }
        }
        rebuildFilteredList();
        setStatusMessage(
            QString::fromUtf8(updated.entryName)
                + (updated.enabled ? QStringLiteral(" enabled.") : QStringLiteral(" disabled (reversible).")),
            false);
    } else {
        setStatusMessage(QString::fromUtf8(res.error().message), true);
    }
}

void StartupViewModel::applyEntries(std::vector<optimizer::StartupEntry> nextEntries) {
    allEntries_ = std::move(nextEntries);
    rebuildFilteredList();
}

void StartupViewModel::rebuildFilteredList() {
    QVariantList out;
    int enabledTotal = 0;

    for (const auto& e : allEntries_) {
        if (e.enabled) {
            ++enabledTotal;
        }

        const QString cat = locationCategory(e.location);
        if (locationFilter_ != QStringLiteral("all") && cat != locationFilter_) {
            continue;
        }

        const QString nameQ = QString::fromUtf8(e.entryName);
        const QString cmdQ = QString::fromUtf8(e.command);
        const QString pubQ = QString::fromUtf8(e.publisher);

        if (!searchQuery_.isEmpty()
            && !nameQ.contains(searchQuery_, Qt::CaseInsensitive)
            && !cmdQ.contains(searchQuery_, Qt::CaseInsensitive)
            && !pubQ.contains(searchQuery_, Qt::CaseInsensitive)) {
            continue;
        }

        QVariantMap row;
        row.insert(QStringLiteral("id"), QString::fromUtf8(e.id));
        row.insert(QStringLiteral("entryName"), nameQ);
        row.insert(QStringLiteral("command"), cmdQ);
        row.insert(QStringLiteral("publisher"), pubQ);
        row.insert(QStringLiteral("locationKey"), QString::fromUtf8(optimizer::startupLocationToString(e.location)));
        row.insert(QStringLiteral("locationLabel"), locationLabel(e.location));
        row.insert(QStringLiteral("enabled"), e.enabled);
        row.insert(QStringLiteral("requiresElevation"), e.requiresElevation);
        row.insert(QStringLiteral("canToggle"), e.canToggle);
        row.insert(QStringLiteral("readOnlyReason"), QString::fromUtf8(e.readOnlyReason));
        out.append(std::move(row));
    }

    enabledCount_ = enabledTotal;
    filteredEntries_ = std::move(out);
    emit entriesChanged();
}

void StartupViewModel::setStatusMessage(QString msg, bool isError) {
    lastStatusMessage_ = std::move(msg);
    lastStatusIsError_ = isError;
    emit statusMessageChanged();
}

QString StartupViewModel::locationLabel(optimizer::StartupLocation loc) {
    switch (loc) {
        case optimizer::StartupLocation::HkcuRun:
            return QStringLiteral("HKCU Run");
        case optimizer::StartupLocation::HkcuRunOnce:
            return QStringLiteral("HKCU RunOnce");
        case optimizer::StartupLocation::HklmRun:
            return QStringLiteral("HKLM Run");
        case optimizer::StartupLocation::HklmRunOnce:
            return QStringLiteral("HKLM RunOnce");
        case optimizer::StartupLocation::UserStartupFolder:
            return QStringLiteral("User Startup");
        case optimizer::StartupLocation::CommonStartupFolder:
            return QStringLiteral("Common Startup");
        case optimizer::StartupLocation::ScheduledTask:
            return QStringLiteral("Scheduled Task");
    }
    return QStringLiteral("Unknown");
}

QString StartupViewModel::locationCategory(optimizer::StartupLocation loc) {
    switch (loc) {
        case optimizer::StartupLocation::HkcuRun:
        case optimizer::StartupLocation::HkcuRunOnce:
            return QStringLiteral("hkcu");
        case optimizer::StartupLocation::HklmRun:
        case optimizer::StartupLocation::HklmRunOnce:
            return QStringLiteral("hklm");
        case optimizer::StartupLocation::UserStartupFolder:
        case optimizer::StartupLocation::CommonStartupFolder:
            return QStringLiteral("folder");
        case optimizer::StartupLocation::ScheduledTask:
            return QStringLiteral("task");
    }
    return QStringLiteral("all");
}

} // namespace lcc::app
