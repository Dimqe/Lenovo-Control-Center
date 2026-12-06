#include "OptimizerViewModel.hpp"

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
    return QStringLiteral("safe");
}

} // namespace

OptimizerViewModel::OptimizerViewModel(
    std::shared_ptr<optimizer::SettingsEngine> settingsEngine,
    std::shared_ptr<optimizer::BloatwareDetector> bloatwareDetector,
    ConfirmDialogBridge* confirmDialog,
    QObject* parent)
    : QObject(parent)
    , settingsEngine_(std::move(settingsEngine))
    , bloatwareDetector_(std::move(bloatwareDetector))
    , confirmDialog_(confirmDialog) {}

OptimizerViewModel::~OptimizerViewModel() {
    shutdown();
}

void OptimizerViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    joinWorkers();
}

void OptimizerViewModel::joinWorkers() {
    if (settingsWorker_.joinable()) {
        settingsWorker_.request_stop();
        settingsWorker_.join();
    }
    if (bloatwareWorker_.joinable()) {
        bloatwareWorker_.request_stop();
        bloatwareWorker_.join();
    }
}

void OptimizerViewModel::setActiveTab(const QString& tab) {
    static const QStringList kAllowed = {
        QStringLiteral("startup"),
        QStringLiteral("cleaner"),
        QStringLiteral("storage"),
        QStringLiteral("settings"),
        QStringLiteral("bloatware"),
    };
    if (!kAllowed.contains(tab) || activeTab_ == tab) {
        return;
    }
    activeTab_ = tab;
    emit activeTabChanged();
}

void OptimizerViewModel::setSettingsCategoryFilter(const QString& filter) {
    if (settingsCategoryFilter_ == filter) {
        return;
    }
    settingsCategoryFilter_ = filter;
    rebuildFilteredSettings();
    emit settingsFilterChanged();
}

void OptimizerViewModel::setSettingsSearchQuery(const QString& query) {
    const QString trimmed = query.trimmed();
    if (settingsSearchQuery_ == trimmed) {
        return;
    }
    settingsSearchQuery_ = trimmed;
    rebuildFilteredSettings();
    emit settingsFilterChanged();
}

void OptimizerViewModel::refreshSettings() {
    if (shutDown_ || !settingsEngine_ || settingsBusy_) {
        return;
    }
    if (settingsWorker_.joinable()) {
        settingsWorker_.join();
    }
    settingsBusy_ = true;
    emit settingsBusyChanged();

    auto eng = settingsEngine_;
    auto alive = alive_;
    settingsWorker_ = std::jthread([this, eng = std::move(eng), alive = std::move(alive)]() {
        auto res = eng->inspectAll();
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (res) {
            auto snapsPtr = std::make_shared<std::vector<optimizer::SettingSnapshot>>(std::move(res).value());
            QMetaObject::invokeMethod(
                this,
                [this, alive, snapsPtr = std::move(snapsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    settingsBusy_ = false;
                    emit settingsBusyChanged();
                    applySettingsSnapshots(std::move(*snapsPtr));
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
                    settingsBusy_ = false;
                    emit settingsBusyChanged();
                    setSettingsStatus(toQString(err.message), true);
                },
                Qt::QueuedConnection);
        }
    });
}

void OptimizerViewModel::refreshSettingsSync() {
    if (shutDown_ || !settingsEngine_) {
        return;
    }
    auto res = settingsEngine_->inspectAll();
    if (res) {
        applySettingsSnapshots(std::move(res).value());
    } else {
        setSettingsStatus(toQString(res.error().message), true);
    }
}

void OptimizerViewModel::applySettingsSnapshots(std::vector<optimizer::SettingSnapshot> snaps) {
    allSettings_ = std::move(snaps);
    settingsRecommendedCount_ = 0;
    for (const auto& s : allSettings_) {
        if (s.isRecommended) {
            ++settingsRecommendedCount_;
        }
    }
    rebuildFilteredSettings();
}

void OptimizerViewModel::rebuildFilteredSettings() {
    QVariantList out;
    const QString queryLower = settingsSearchQuery_.toLower();

    for (const auto& s : allSettings_) {
        const QString cat = toQString(optimizer::settingCategoryToString(s.definition.category));
        if (settingsCategoryFilter_ != QStringLiteral("all") && cat != settingsCategoryFilter_) {
            continue;
        }
        const QString title = toQString(s.definition.title);
        const QString desc = toQString(s.definition.description);
        if (!queryLower.isEmpty() &&
            !title.toLower().contains(queryLower) &&
            !desc.toLower().contains(queryLower)) {
            continue;
        }

        QVariantMap m;
        m.insert(QStringLiteral("id"), toQString(s.definition.id));
        m.insert(QStringLiteral("title"), title);
        m.insert(QStringLiteral("description"), desc);
        m.insert(QStringLiteral("category"), cat);
        m.insert(QStringLiteral("scope"), toQString(optimizer::settingScopeToString(s.definition.scope)));
        m.insert(QStringLiteral("requiresElevation"), s.definition.scope == optimizer::SettingScope::LocalMachine);
        m.insert(QStringLiteral("requiresReboot"), s.definition.requiresReboot);
        m.insert(QStringLiteral("isRecommended"), s.isRecommended);
        m.insert(QStringLiteral("readable"), s.readable);
        m.insert(QStringLiteral("currentLabel"),
            toQString(optimizer::formatSettingValueDisplay(s.definition, s.valueExists, s.currentValue)));
        m.insert(QStringLiteral("recommendedLabel"), toQString(s.definition.recommendedLabel));
        m.insert(QStringLiteral("defaultLabel"), toQString(s.definition.defaultLabel));
        out.push_back(m);
    }

    filteredSettings_ = std::move(out);
    emit settingsChanged();
}

void OptimizerViewModel::requestToggleSetting(const QString& settingId, bool applyRecommended) {
    if (shutDown_ || !settingsEngine_ || settingsBusy_) {
        return;
    }
    const std::string idUtf8 = settingId.toUtf8().toStdString();
    const auto* def = optimizer::findCuratedSetting(idUtf8);
    if (def == nullptr) {
        setSettingsStatus(QStringLiteral("Setting is not in the curated allowlist."), true);
        return;
    }

    const int64_t targetValue = applyRecommended ? def->recommendedValue : def->defaultValue;
    auto planRes = settingsEngine_->dryRunSingle(idUtf8, targetValue);
    if (!planRes) {
        setSettingsStatus(toQString(planRes.error().message), true);
        return;
    }
    if (planRes.value().changes.empty()) {
        setSettingsStatus(QStringLiteral("Setting is already at the requested value."), false);
        return;
    }
    presentSettingsPlan(std::move(planRes).value());
}

void OptimizerViewModel::requestApplyAllRecommended() {
    if (shutDown_ || !settingsEngine_ || settingsBusy_) {
        return;
    }
    auto planRes = settingsEngine_->dryRunRecommended({}, false);
    if (!planRes) {
        setSettingsStatus(toQString(planRes.error().message), true);
        return;
    }
    if (planRes.value().changes.empty()) {
        setSettingsStatus(QStringLiteral("All Standard User (HKCU) curated settings are already at recommended values."), false);
        return;
    }
    presentSettingsPlan(std::move(planRes).value());
}

void OptimizerViewModel::presentSettingsPlan(optimizer::SettingsDryRunPlan plan) {
    if (confirmDialog_ == nullptr) {
        executeSettingsPlan(std::move(plan), true);
        return;
    }

    ConfirmDialogRequest req;
    req.title = toQString(plan.preview.title);
    req.description = toQString(plan.preview.summary);
    req.riskLevel = riskToString(plan.preview.risk);
    req.requiresElevation = plan.preview.requiresElevation;
    req.reversible = plan.preview.reversible;
    req.requireIrreversibleAck = false;
    req.targetSummary = QStringLiteral("%1 curated setting change(s)").arg(plan.changes.size());
    req.confirmText = QStringLiteral("Apply Changes");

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
        executeSettingsPlan(std::move(plan), confirmed);
    };

    if (!confirmDialog_->requestConfirmation(std::move(req))) {
        setSettingsStatus(QStringLiteral("Another confirmation dialog is already open."), true);
    }
}

void OptimizerViewModel::executeSettingsPlan(optimizer::SettingsDryRunPlan plan, bool confirmed) {
    if (shutDown_ || !settingsEngine_) {
        return;
    }
    if (settingsWorker_.joinable()) {
        settingsWorker_.join();
    }
    settingsBusy_ = true;
    emit settingsBusyChanged();

    auto eng = settingsEngine_;
    auto alive = alive_;
    settingsWorker_ = std::jthread([this, eng = std::move(eng), alive = std::move(alive), plan = std::move(plan), confirmed]() {
        auto res = eng->applyPlan(plan, confirmed);
        auto inspectRes = eng->inspectAll();
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }

        auto snapsPtr = inspectRes.hasValue()
            ? std::make_shared<std::vector<optimizer::SettingSnapshot>>(std::move(inspectRes).value())
            : nullptr;

        if (res) {
            const auto summary = res.value();
            QMetaObject::invokeMethod(
                this,
                [this, alive, summary, snapsPtr = std::move(snapsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    settingsBusy_ = false;
                    emit settingsBusyChanged();
                    if (snapsPtr) {
                        applySettingsSnapshots(std::move(*snapsPtr));
                    }
                    QString msg = QStringLiteral("Applied %1 setting change(s) (reversible via Audit Log).")
                        .arg(summary.appliedCount);
                    if (summary.requiresReboot) {
                        msg += QStringLiteral(" Restart Windows to take effect.");
                    }
                    setSettingsStatus(msg, false);
                },
                Qt::QueuedConnection);
        } else {
            const Error err = res.error();
            QMetaObject::invokeMethod(
                this,
                [this, alive, err, snapsPtr = std::move(snapsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    settingsBusy_ = false;
                    emit settingsBusyChanged();
                    if (snapsPtr) {
                        applySettingsSnapshots(std::move(*snapsPtr));
                    }
                    setSettingsStatus(toQString(err.message), err.code != ErrorCode::Cancelled);
                },
                Qt::QueuedConnection);
        }
    });
}

void OptimizerViewModel::setSettingsStatus(QString msg, bool isError) {
    if (settingsStatusMessage_ == msg && settingsStatusIsError_ == isError) {
        return;
    }
    settingsStatusMessage_ = std::move(msg);
    settingsStatusIsError_ = isError;
    emit settingsStatusChanged();
}

void OptimizerViewModel::setBloatwareFilter(const QString& filter) {
    if (bloatwareFilter_ == filter) {
        return;
    }
    bloatwareFilter_ = filter;
    rebuildFilteredBloatware();
    emit bloatwareFilterChanged();
}

void OptimizerViewModel::setBloatwareSearchQuery(const QString& query) {
    const QString trimmed = query.trimmed();
    if (bloatwareSearchQuery_ == trimmed) {
        return;
    }
    bloatwareSearchQuery_ = trimmed;
    rebuildFilteredBloatware();
    emit bloatwareFilterChanged();
}

void OptimizerViewModel::refreshBloatware() {
    if (shutDown_ || !bloatwareDetector_ || bloatwareBusy_) {
        return;
    }
    if (bloatwareWorker_.joinable()) {
        bloatwareWorker_.join();
    }
    bloatwareBusy_ = true;
    emit bloatwareBusyChanged();

    auto det = bloatwareDetector_;
    auto alive = alive_;
    bloatwareWorker_ = std::jthread([this, det = std::move(det), alive = std::move(alive)]() {
        auto res = det->scanInstalled();
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (res) {
            auto itemsPtr = std::make_shared<std::vector<optimizer::ClassifiedSoftwareItem>>(std::move(res).value());
            QMetaObject::invokeMethod(
                this,
                [this, alive, itemsPtr = std::move(itemsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    bloatwareBusy_ = false;
                    emit bloatwareBusyChanged();
                    applySoftwareList(std::move(*itemsPtr));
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
                    bloatwareBusy_ = false;
                    emit bloatwareBusyChanged();
                    setBloatwareStatus(toQString(err.message), true);
                },
                Qt::QueuedConnection);
        }
    });
}

void OptimizerViewModel::refreshBloatwareSync() {
    if (shutDown_ || !bloatwareDetector_) {
        return;
    }
    auto res = bloatwareDetector_->scanInstalled();
    if (res) {
        applySoftwareList(std::move(res).value());
    } else {
        setBloatwareStatus(toQString(res.error().message), true);
    }
}

void OptimizerViewModel::applySoftwareList(std::vector<optimizer::ClassifiedSoftwareItem> items) {
    allSoftware_ = std::move(items);
    bloatwareCount_ = 0;
    optionalCount_ = 0;
    protectedCount_ = 0;
    for (const auto& entry : allSoftware_) {
        switch (entry.classification) {
            case optimizer::BloatwareClassification::Bloatware: ++bloatwareCount_; break;
            case optimizer::BloatwareClassification::Optional: ++optionalCount_; break;
            case optimizer::BloatwareClassification::ProtectedSystem: ++protectedCount_; break;
            case optimizer::BloatwareClassification::Normal: break;
        }
    }
    rebuildFilteredBloatware();
}

void OptimizerViewModel::rebuildFilteredBloatware() {
    QVariantList out;
    const QString queryLower = bloatwareSearchQuery_.toLower();

    for (const auto& entry : allSoftware_) {
        const QString cls = toQString(optimizer::bloatwareClassificationToString(entry.classification));
        if (bloatwareFilter_ != QStringLiteral("all") && cls != bloatwareFilter_) {
            continue;
        }
        const QString name = toQString(entry.item.displayName);
        const QString pub = toQString(entry.item.publisher);
        const QString pkg = toQString(entry.item.packageName);
        if (!queryLower.isEmpty() &&
            !name.toLower().contains(queryLower) &&
            !pub.toLower().contains(queryLower) &&
            !pkg.toLower().contains(queryLower)) {
            continue;
        }

        QVariantMap m;
        m.insert(QStringLiteral("id"), toQString(entry.item.id));
        m.insert(QStringLiteral("displayName"), name);
        m.insert(QStringLiteral("publisher"), pub);
        m.insert(QStringLiteral("version"), toQString(entry.item.version));
        m.insert(QStringLiteral("kind"), toQString(optimizer::softwareKindToString(entry.item.kind)));
        m.insert(QStringLiteral("classification"), cls);
        m.insert(QStringLiteral("reason"), toQString(entry.reason));
        m.insert(QStringLiteral("canRemove"), entry.canRemove);
        m.insert(QStringLiteral("blockReason"), toQString(entry.blockReason));
        m.insert(QStringLiteral("requiresElevation"), entry.item.requiresElevation);
        out.push_back(m);
    }

    filteredBloatware_ = std::move(out);
    emit bloatwareChanged();
}

void OptimizerViewModel::requestRemoveSoftware(const QString& itemId) {
    if (shutDown_ || !bloatwareDetector_ || bloatwareBusy_) {
        return;
    }
    const std::string idUtf8 = itemId.toUtf8().toStdString();
    auto it = std::find_if(allSoftware_.begin(), allSoftware_.end(), [&](const auto& e) {
        return e.item.id == idUtf8;
    });
    if (it == allSoftware_.end()) {
        setBloatwareStatus(QStringLiteral("Selected package is no longer in the scanned list."), true);
        return;
    }

    auto planRes = bloatwareDetector_->dryRunRemove(*it);
    if (!planRes) {
        setBloatwareStatus(toQString(planRes.error().message), true);
        return;
    }

    optimizer::BloatwareRemovalPlan plan = std::move(planRes).value();
    if (confirmDialog_ == nullptr) {
        executeRemovalPlan(std::move(plan), true);
        return;
    }

    ConfirmDialogRequest req;
    req.title = toQString(plan.preview.title);
    req.description = toQString(plan.preview.summary);
    req.riskLevel = riskToString(plan.preview.risk);
    req.requiresElevation = plan.preview.requiresElevation;
    req.reversible = false;
    req.requireIrreversibleAck = true;
    req.irreversibleAckText = QStringLiteral("I understand uninstalling this package cannot be rolled back automatically.");
    req.targetSummary = toQString(plan.target.item.displayName);
    req.confirmText = QStringLiteral("Uninstall");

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
        executeRemovalPlan(std::move(plan), confirmed);
    };

    if (!confirmDialog_->requestConfirmation(std::move(req))) {
        setBloatwareStatus(QStringLiteral("Another confirmation dialog is already open."), true);
    }
}

void OptimizerViewModel::executeRemovalPlan(optimizer::BloatwareRemovalPlan plan, bool confirmed) {
    if (shutDown_ || !bloatwareDetector_) {
        return;
    }
    if (bloatwareWorker_.joinable()) {
        bloatwareWorker_.join();
    }
    bloatwareBusy_ = true;
    emit bloatwareBusyChanged();

    auto det = bloatwareDetector_;
    auto alive = alive_;
    bloatwareWorker_ = std::jthread([this, det = std::move(det), alive = std::move(alive), plan = std::move(plan), confirmed]() {
        auto res = det->executeRemoval(plan, confirmed);
        auto scanRes = det->scanInstalled();
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }

        auto itemsPtr = scanRes.hasValue()
            ? std::make_shared<std::vector<optimizer::ClassifiedSoftwareItem>>(std::move(scanRes).value())
            : nullptr;

        if (res) {
            const auto summary = res.value();
            QMetaObject::invokeMethod(
                this,
                [this, alive, summary, itemsPtr = std::move(itemsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    bloatwareBusy_ = false;
                    emit bloatwareBusyChanged();
                    if (itemsPtr) {
                        applySoftwareList(std::move(*itemsPtr));
                    }
                    setBloatwareStatus(toQString(summary.note), false);
                },
                Qt::QueuedConnection);
        } else {
            const Error err = res.error();
            QMetaObject::invokeMethod(
                this,
                [this, alive, err, itemsPtr = std::move(itemsPtr)]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    bloatwareBusy_ = false;
                    emit bloatwareBusyChanged();
                    if (itemsPtr) {
                        applySoftwareList(std::move(*itemsPtr));
                    }
                    setBloatwareStatus(toQString(err.message), err.code != ErrorCode::Cancelled);
                },
                Qt::QueuedConnection);
        }
    });
}

void OptimizerViewModel::setBloatwareStatus(QString msg, bool isError) {
    if (bloatwareStatusMessage_ == msg && bloatwareStatusIsError_ == isError) {
        return;
    }
    bloatwareStatusMessage_ = std::move(msg);
    bloatwareStatusIsError_ = isError;
    emit bloatwareStatusChanged();
}

} // namespace lcc::app
