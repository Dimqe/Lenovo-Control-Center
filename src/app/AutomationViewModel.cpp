#include "AutomationViewModel.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QSaveFile>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <utility>

namespace lcc::app {

namespace {

QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

std::string toStdString(const QString& qs) {
    const QByteArray bytes = qs.toUtf8();
    return std::string(bytes.constData(), static_cast<size_t>(bytes.size()));
}

QString makeSlug(const QString& input, const QString& fallback) {
    QString slug;
    const QString lower = input.trimmed().toLower();
    for (QChar ch : lower) {
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
            (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))) {
            slug.append(ch);
        } else if (ch == QLatin1Char(' ') || ch == QLatin1Char('-') || ch == QLatin1Char('_')) {
            if (!slug.isEmpty() && slug.back() != QLatin1Char('-')) {
                slug.append(QLatin1Char('-'));
            }
        }
    }
    while (slug.endsWith(QLatin1Char('-'))) {
        slug.chop(1);
    }
    return slug.isEmpty() ? fallback : slug;
}

QJsonObject parseJsonObj(const std::string& jsonText) {
    if (jsonText.empty()) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(
        QByteArray(jsonText.data(), static_cast<qsizetype>(jsonText.size())));
    return doc.isObject() ? doc.object() : QJsonObject{};
}

QString triggerSummaryFor(const automation::AutomationRule& r) {
    const QJsonObject p = parseJsonObj(r.triggerParamsJson);
    if (r.triggerType == "hotkey") {
        return QStringLiteral("Hotkey: %1").arg(p.value(QStringLiteral("hotkey")).toString(QStringLiteral("(unset)")));
    }
    if (r.triggerType == "process") {
        return QStringLiteral("Process %1 (%2)")
            .arg(p.value(QStringLiteral("processName")).toString(QStringLiteral("(unset)")),
                 p.value(QStringLiteral("mode")).toString(QStringLiteral("start")));
    }
    if (r.triggerType == "power") {
        return QStringLiteral("Power: %1").arg(p.value(QStringLiteral("targetState")).toString(QStringLiteral("ac")));
    }
    if (r.triggerType == "sensor_threshold") {
        return QStringLiteral("Sensor %1 %2 %3 (reset %4)")
            .arg(p.value(QStringLiteral("sensorId")).toString(QStringLiteral("sensor")),
                 p.value(QStringLiteral("direction")).toString(QStringLiteral("above")) == QStringLiteral("below")
                     ? QStringLiteral("<=") : QStringLiteral(">="),
                 QString::number(p.value(QStringLiteral("triggerThreshold")).toDouble(85.0)),
                 QString::number(p.value(QStringLiteral("resetThreshold")).toDouble(75.0)));
    }
    return QStringLiteral("Manual trigger");
}

QString actionSummaryFor(const ActionConfig& a) {
    const QJsonObject p = parseJsonObj(a.paramsJson);
    if (a.actionType == "power_plan") {
        return QStringLiteral("Power Plan: %1").arg(p.value(QStringLiteral("schemeGuid")).toString());
    }
    if (a.actionType == "audio_volume") {
        const bool hasVol = p.contains(QStringLiteral("volumePercent"));
        const bool hasMute = p.contains(QStringLiteral("muted"));
        QStringList parts;
        if (hasVol) {
            parts.append(QStringLiteral("Volume %1%").arg(p.value(QStringLiteral("volumePercent")).toInt()));
        }
        if (hasMute) {
            parts.append(p.value(QStringLiteral("muted")).toBool() ? QStringLiteral("Mute") : QStringLiteral("Unmute"));
        }
        return QStringLiteral("WASAPI Audio: %1").arg(parts.join(QStringLiteral(", ")));
    }
    if (a.actionType == "launch_app") {
        return QStringLiteral("Launch: %1").arg(p.value(QStringLiteral("executablePath")).toString());
    }
    if (a.actionType == "close_app") {
        return QStringLiteral("Close: %1").arg(p.value(QStringLiteral("processName")).toString());
    }
    if (a.actionType == "toast") {
        return QStringLiteral("Toast: %1").arg(p.value(QStringLiteral("title")).toString(QStringLiteral("Notification")));
    }
    if (a.actionType == "macro") {
        return QStringLiteral("Keyboard Macro (%1 steps)").arg(p.value(QStringLiteral("steps")).toArray().size());
    }
    if (a.actionType == "powershell") {
        const QString script = p.value(QStringLiteral("script")).toString();
        const QString firstLine = script.section(QLatin1Char('\n'), 0, 0).trimmed();
        return QStringLiteral("PowerShell: %1").arg(firstLine.left(48));
    }
    return toQString(a.actionType);
}

automation::AutomationProfile makeDefaultProfile() {
    automation::AutomationProfile p;
    p.schemaVersion = 1u;
    p.id = "default";
    p.name = "Default Automation";
    p.enabled = true;
    return p;
}

} // namespace

AutomationViewModel::AutomationViewModel(
    std::shared_ptr<automation::AutomationEngine> engine,
    std::filesystem::path storagePath,
    std::shared_ptr<automation::PowerShellAction> powerShellAction,
    std::shared_ptr<automation::MacroAction> macroAction,
    std::shared_ptr<automation::MacroRecursionGuard> recursionGuard,
    std::shared_ptr<IProcessAdapter> processAdapter,
    std::shared_ptr<automation::IPowerSourceMonitor> powerMonitor,
    std::shared_ptr<ITelemetryHub> telemetryHub,
    HotkeyBackendFactory hotkeyBackendFactory,
    QObject* parent)
    : QObject(parent)
    , engine_(std::move(engine))
    , storagePath_(std::move(storagePath))
    , powerShellAction_(std::move(powerShellAction))
    , macroAction_(std::move(macroAction))
    , recursionGuard_(std::move(recursionGuard))
    , processAdapter_(std::move(processAdapter))
    , powerMonitor_(std::move(powerMonitor))
    , telemetryHub_(std::move(telemetryHub))
    , hotkeyBackendFactory_(std::move(hotkeyBackendFactory)) {
    auto alive = alive_;
    if (engine_) {
        engine_->setLogCallback([this, alive](const automation::AutomationLogEntry& entry) {
            if (!alive->load(std::memory_order_acquire)) {
                return;
            }
            const QString level = toQString(entry.level);
            const QString source = entry.ruleId.empty()
                ? toQString(entry.actionType)
                : QStringLiteral("%1/%2").arg(toQString(entry.ruleId), toQString(entry.actionType));
            const QString msg = toQString(entry.message);
            QMetaObject::invokeMethod(
                this,
                [this, alive, level, source, msg]() {
                    if (!alive->load(std::memory_order_acquire)) {
                        return;
                    }
                    appendLogEntryOnUiThread(level, source, msg);
                },
                Qt::QueuedConnection);
        });
    }

    if (powerShellAction_) {
        powerShellAction_->setOutputObserver(
            [this, alive](automation::ScriptOutputStream stream, std::string_view utf8Chunk) {
                if (!alive->load(std::memory_order_acquire)) {
                    return;
                }
                const QString level = (stream == automation::ScriptOutputStream::Stderr)
                    ? QStringLiteral("error")
                    : QStringLiteral("stdout");
                const QString chunk = toQString(utf8Chunk).trimmed();
                if (chunk.isEmpty()) {
                    return;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, alive, level, chunk]() {
                        if (!alive->load(std::memory_order_acquire)) {
                            return;
                        }
                        appendLogEntryOnUiThread(level, QStringLiteral("powershell"), chunk);
                    },
                    Qt::QueuedConnection);
            });
    }

    profiles_.push_back(makeDefaultProfile());
    activeProfileId_ = QStringLiteral("default");
    rebuildVariants();
}

AutomationViewModel::~AutomationViewModel() {
    shutdown();
}

void AutomationViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);
    manualRunStop_.request_stop();
    if (powerShellAction_) {
        powerShellAction_->setOutputObserver(nullptr);
    }
    if (engine_) {
        engine_->setLogCallback(nullptr);
        engine_->stop();
    }
    joinRunWorker();
    engineRunning_ = false;
    actionExecuting_ = false;
}

void AutomationViewModel::joinRunWorker() {
    if (runWorker_.joinable()) {
        runWorker_.request_stop();
        runWorker_.join();
    }
}

bool AutomationViewModel::macrosOptInEnabled() const noexcept {
    return macroAction_ ? macroAction_->isOptInEnabled() : false;
}

void AutomationViewModel::setMacrosOptInEnabled(bool enabled) {
    if (!macroAction_) {
        return;
    }
    if (macroAction_->isOptInEnabled() == enabled) {
        return;
    }
    macroAction_->setOptInEnabled(enabled);
    emit macrosOptInChanged();
    setStatus(
        enabled ? QStringLiteral("Opt-in keyboard macros enabled (anti-recursion guard active).")
                : QStringLiteral("Keyboard macros disabled."),
        false);
}

bool AutomationViewModel::loadProfiles() {
    recoveredFromCorrupt_ = false;
    std::error_code ec;
    if (storagePath_.empty() || !std::filesystem::exists(storagePath_, ec)) {
        profiles_.clear();
        profiles_.push_back(makeDefaultProfile());
        activeProfileId_ = QStringLiteral("default");
        (void)saveProfilesToDisk();
        rebuildVariants();
        syncActiveProfileToEngine();
        return true;
    }

    std::ifstream ifs(storagePath_, std::ios::binary);
    if (!ifs.is_open()) {
        setStatus(QStringLiteral("Unable to open automation profiles file."), true);
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    ifs.close();
    const std::string raw = oss.str();

    const QJsonDocument doc = QJsonDocument::fromJson(
        QByteArray(raw.data(), static_cast<qsizetype>(raw.size())));
    if (!doc.isObject() || !doc.object().contains(QStringLiteral("profiles")) ||
        !doc.object().value(QStringLiteral("profiles")).isArray()) {
        // Corrupt file recovery -> quarantine to .corrupt.bak
        std::filesystem::path backup = storagePath_;
        backup += ".corrupt.bak";
        std::filesystem::rename(storagePath_, backup, ec);
        recoveredFromCorrupt_ = true;
        profiles_.clear();
        profiles_.push_back(makeDefaultProfile());
        activeProfileId_ = QStringLiteral("default");
        (void)saveProfilesToDisk();
        rebuildVariants();
        syncActiveProfileToEngine();
        setStatus(QStringLiteral("Corrupt automation.json backed up to .corrupt.bak and restored defaults."), true);
        return false;
    }

    const QJsonObject rootObj = doc.object();
    const QJsonArray arr = rootObj.value(QStringLiteral("profiles")).toArray();
    std::vector<automation::AutomationProfile> loaded;
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QByteArray profBytes = QJsonDocument(val.toObject()).toJson(QJsonDocument::Compact);
        auto profRes = automation::deserializeLocalProfileJson(
            std::string_view(profBytes.constData(), static_cast<size_t>(profBytes.size())));
        if (profRes) {
            // Re-verify approval status on every load: if any approval-gated action lacks a valid hash,
            // enforce requiresReview = true and enabled = false.
            for (auto& r : profRes.value().rules) {
                for (const auto& a : r.actions) {
                    if (automation::actionRequiresPreviewApproval(a.actionType) &&
                        !automation::isActionContentApproved(a)) {
                        r.requiresReview = true;
                        r.enabled = false;
                    }
                }
            }
            loaded.push_back(std::move(profRes.value()));
        }
    }

    if (loaded.empty()) {
        loaded.push_back(makeDefaultProfile());
    }

    profiles_ = std::move(loaded);
    const QString savedActive = rootObj.value(QStringLiteral("activeProfileId")).toString();
    const bool activeFound = std::any_of(profiles_.begin(), profiles_.end(), [&](const auto& p) {
        return toQString(p.id) == savedActive;
    });
    activeProfileId_ = activeFound ? savedActive : toQString(profiles_.front().id);

    rebuildVariants();
    syncActiveProfileToEngine();
    return true;
}

bool AutomationViewModel::saveProfilesToDisk() const {
    if (storagePath_.empty()) {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(storagePath_.parent_path(), ec);

    QJsonArray arr;
    for (const auto& p : profiles_) {
        const std::string profJson = automation::serializeProfileToJson(p);
        const QJsonDocument pd = QJsonDocument::fromJson(
            QByteArray(profJson.data(), static_cast<qsizetype>(profJson.size())));
        if (pd.isObject()) {
            arr.append(pd.object());
        }
    }

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("activeProfileId"), activeProfileId_);
    root.insert(QStringLiteral("profiles"), arr);

    QSaveFile file(QString::fromStdWString(storagePath_.wstring()));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

automation::AutomationProfile* AutomationViewModel::findActiveProfileMutable() {
    const std::string id = toStdString(activeProfileId_);
    for (auto& p : profiles_) {
        if (p.id == id) {
            return &p;
        }
    }
    return profiles_.empty() ? nullptr : &profiles_.front();
}

const automation::AutomationProfile* AutomationViewModel::findActiveProfileConst() const {
    const std::string id = toStdString(activeProfileId_);
    for (const auto& p : profiles_) {
        if (p.id == id) {
            return &p;
        }
    }
    return profiles_.empty() ? nullptr : &profiles_.front();
}

bool AutomationViewModel::createProfile(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Profile name must not be empty."), true);
        return false;
    }

    QString baseId = makeSlug(trimmed, QStringLiteral("profile"));
    QString uniqueId = baseId;
    int suffix = 2;
    while (std::any_of(profiles_.begin(), profiles_.end(), [&](const auto& p) {
        return toQString(p.id) == uniqueId;
    })) {
        uniqueId = QStringLiteral("%1-%2").arg(baseId).arg(suffix++);
    }

    automation::AutomationProfile p;
    p.schemaVersion = 1u;
    p.id = toStdString(uniqueId);
    p.name = toStdString(trimmed);
    p.enabled = true;
    profiles_.push_back(std::move(p));
    activeProfileId_ = uniqueId;

    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    setStatus(QStringLiteral("Created profile '%1'.").arg(trimmed), false);
    return true;
}

bool AutomationViewModel::selectProfile(const QString& profileId) {
    const std::string id = toStdString(profileId);
    const bool found = std::any_of(profiles_.begin(), profiles_.end(), [&](const auto& p) {
        return p.id == id;
    });
    if (!found) {
        setStatus(QStringLiteral("Profile not found."), true);
        return false;
    }
    if (activeProfileId_ == profileId) {
        return true;
    }
    activeProfileId_ = profileId;
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    return true;
}

bool AutomationViewModel::selectProfileByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(profiles_.size())) {
        return false;
    }
    return selectProfile(toQString(profiles_[static_cast<size_t>(index)].id));
}

bool AutomationViewModel::renameActiveProfile(const QString& newName) {
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty()) {
        setStatus(QStringLiteral("Profile name must not be empty."), true);
        return false;
    }
    auto* active = findActiveProfileMutable();
    if (!active) {
        return false;
    }
    active->name = toStdString(trimmed);
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    setStatus(QStringLiteral("Renamed profile to '%1'.").arg(trimmed), false);
    return true;
}

bool AutomationViewModel::setActiveProfileEnabled(bool enabled) {
    auto* active = findActiveProfileMutable();
    if (!active) {
        return false;
    }
    active->enabled = enabled;
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    return true;
}

bool AutomationViewModel::deleteProfile(const QString& profileId) {
    if (profiles_.size() <= 1u) {
        setStatus(QStringLiteral("At least one automation profile must remain."), true);
        return false;
    }
    const std::string id = toStdString(profileId);
    const auto it = std::find_if(profiles_.begin(), profiles_.end(), [&](const auto& p) {
        return p.id == id;
    });
    if (it == profiles_.end()) {
        return false;
    }
    profiles_.erase(it);
    if (activeProfileId_ == profileId) {
        activeProfileId_ = toQString(profiles_.front().id);
    }
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    setStatus(QStringLiteral("Deleted automation profile."), false);
    return true;
}

QString AutomationViewModel::exportActiveProfileJson() const {
    const auto* active = findActiveProfileConst();
    if (!active) {
        return {};
    }
    return toQString(automation::serializeProfileToJson(*active));
}

bool AutomationViewModel::importProfileJson(const QString& jsonText) {
    // Delegate directly to Layer 3 importExternalProfileJson() which enforces clearApproval()!
    auto importedRes = automation::importExternalProfileJson(toStdString(jsonText));
    if (!importedRes) {
        setStatus(toQString(importedRes.error().message), true);
        return false;
    }

    auto profile = std::move(importedRes.value());
    QString baseId = toQString(profile.id);
    QString uniqueId = baseId;
    int suffix = 2;
    while (std::any_of(profiles_.begin(), profiles_.end(), [&](const auto& p) {
        return toQString(p.id) == uniqueId;
    })) {
        uniqueId = QStringLiteral("%1-imported-%2").arg(baseId).arg(suffix++);
    }
    profile.id = toStdString(uniqueId);

    int needsReviewCount = 0;
    for (const auto& r : profile.rules) {
        if (r.requiresReview) {
            ++needsReviewCount;
        }
    }

    profiles_.push_back(std::move(profile));
    activeProfileId_ = uniqueId;
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();

    if (needsReviewCount > 0) {
        setStatus(
            QStringLiteral("Imported profile: %1 script rule(s) marked 'Needs Review' until preview-approved.")
                .arg(needsReviewCount),
            false);
    } else {
        setStatus(QStringLiteral("Imported automation profile."), false);
    }
    return true;
}

QString AutomationViewModel::validateRuleHotkey(const QString& hotkeySpec, const QString& ignoreRuleId) const {
    const QString trimmed = hotkeySpec.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("Hotkey cannot be empty.");
    }
    auto parsed = launcher::parseHotkeyString(toStdString(trimmed));
    if (!parsed) {
        return toQString(parsed.error().message);
    }
    const std::string normalized = launcher::formatHotkeyChord(parsed.value());
    const std::string ignoreId = toStdString(ignoreRuleId);

    const auto* active = findActiveProfileConst();
    if (active) {
        for (const auto& r : active->rules) {
            if (r.id == ignoreId || r.triggerType != "hotkey") {
                continue;
            }
            const QJsonObject p = parseJsonObj(r.triggerParamsJson);
            const QString existingSpec = p.value(QStringLiteral("hotkey")).toString();
            auto existingParsed = launcher::parseHotkeyString(toStdString(existingSpec));
            if (existingParsed && launcher::formatHotkeyChord(existingParsed.value()) == normalized) {
                return QStringLiteral("Hotkey '%1' conflicts with rule '%2'.")
                    .arg(toQString(normalized), toQString(r.name));
            }
        }
    }
    return {};
}

bool AutomationViewModel::saveRule(
    const QString& ruleId,
    const QString& name,
    const QString& triggerType,
    const QString& triggerParamsJson,
    const QString& actionType,
    const QString& actionParamsJson,
    int cooldownMs,
    int timeoutMs,
    bool enabled) {
    auto* active = findActiveProfileMutable();
    if (!active) {
        setStatus(QStringLiteral("No active automation profile."), true);
        return false;
    }

    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty()) {
        setStatus(QStringLiteral("Rule name must not be empty."), true);
        return false;
    }

    const QString trigType = triggerType.trimmed().toLower();
    const QString actType = actionType.trimmed().toLower();

    // Validate hotkey trigger conflicts before saving
    if (trigType == QStringLiteral("hotkey")) {
        const QJsonObject tp = parseJsonObj(toStdString(triggerParamsJson));
        const QString hkSpec = tp.value(QStringLiteral("hotkey")).toString();
        const QString hkErr = validateRuleHotkey(hkSpec, ruleId);
        if (!hkErr.isEmpty()) {
            setStatus(hkErr, true);
            return false;
        }
    }

    // Reject RS-09 forbidden default audio device switching fields cleanly in Rule Builder too
    if (actType == QStringLiteral("audio_volume")) {
        const QJsonObject ap = parseJsonObj(toStdString(actionParamsJson));
        if (ap.contains(QStringLiteral("setDefaultDevice")) || ap.contains(QStringLiteral("switchDefaultDevice"))) {
            setStatus(QStringLiteral("Default audio device switching (IPolicyConfig) is excluded per RS-09."), true);
            return false;
        }
    }

    std::string finalId = toStdString(ruleId.trimmed());
    automation::AutomationRule* existing = nullptr;
    if (!finalId.empty()) {
        for (auto& r : active->rules) {
            if (r.id == finalId) {
                existing = &r;
                break;
            }
        }
    } else {
        QString base = makeSlug(trimmedName, QStringLiteral("rule"));
        QString candidate = base;
        int suffix = 2;
        while (std::any_of(active->rules.begin(), active->rules.end(), [&](const auto& r) {
            return toQString(r.id) == candidate;
        })) {
            candidate = QStringLiteral("%1-%2").arg(base).arg(suffix++);
        }
        finalId = toStdString(candidate);
    }

    ActionConfig actCfg;
    actCfg.actionId = finalId + "-act-1";
    actCfg.actionType = toStdString(actType);
    actCfg.paramsJson = toStdString(actionParamsJson.trimmed().isEmpty() ? QStringLiteral("{}") : actionParamsJson);
    actCfg.timeoutMs = static_cast<uint32_t>(std::clamp(timeoutMs, 100, 300000));

    // SECURITY INVARIANT (TASKS.md LCC-024):
    // Any new or edited PowerShell script MUST invalidate approval and require manual preview confirmation!
    bool needsReview = false;
    if (automation::actionRequiresPreviewApproval(actCfg.actionType)) {
        // Preserve existing approval ONLY if actionType and paramsJson are byte-for-byte identical
        if (existing && !existing->actions.empty() &&
            existing->actions[0].actionType == actCfg.actionType &&
            existing->actions[0].paramsJson == actCfg.paramsJson &&
            automation::isActionContentApproved(existing->actions[0])) {
            actCfg.approvedContentSha256 = existing->actions[0].approvedContentSha256;
            needsReview = false;
        } else {
            actCfg.clearApproval();
            needsReview = true;
        }
    }

    automation::AutomationRule rule;
    rule.id = finalId;
    rule.name = toStdString(trimmedName);
    rule.triggerType = toStdString(trigType);
    rule.triggerParamsJson = toStdString(triggerParamsJson.trimmed().isEmpty() ? QStringLiteral("{}") : triggerParamsJson);
    rule.cooldownMs = static_cast<uint32_t>(std::clamp(cooldownMs, 0, 3600000));
    rule.requiresReview = needsReview;
    rule.enabled = needsReview ? false : enabled;
    rule.actions = {std::move(actCfg)};

    if (existing) {
        *existing = std::move(rule);
    } else {
        active->rules.push_back(std::move(rule));
    }

    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();

    if (needsReview) {
        setStatus(QStringLiteral("Rule '%1' saved as 'Needs Review' — preview and approve script before running.").arg(trimmedName), false);
    } else {
        setStatus(QStringLiteral("Saved automation rule '%1'.").arg(trimmedName), false);
    }
    return true;
}

bool AutomationViewModel::deleteRule(const QString& ruleId) {
    auto* active = findActiveProfileMutable();
    if (!active) {
        return false;
    }
    const std::string id = toStdString(ruleId);
    const auto it = std::find_if(active->rules.begin(), active->rules.end(), [&](const auto& r) {
        return r.id == id;
    });
    if (it == active->rules.end()) {
        return false;
    }
    active->rules.erase(it);
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    setStatus(QStringLiteral("Deleted automation rule."), false);
    return true;
}

bool AutomationViewModel::setRuleEnabled(const QString& ruleId, bool enabled) {
    auto* active = findActiveProfileMutable();
    if (!active) {
        return false;
    }
    const std::string id = toStdString(ruleId);
    for (auto& r : active->rules) {
        if (r.id == id) {
            if (enabled && r.requiresReview) {
                setStatus(QStringLiteral("Rule '%1' requires script preview approval before enabling.").arg(toQString(r.name)), true);
                return false;
            }
            r.enabled = enabled;
            (void)saveProfilesToDisk();
            rebuildVariants();
            syncActiveProfileToEngine();
            return true;
        }
    }
    return false;
}

bool AutomationViewModel::requestScriptPreview(const QString& ruleId) {
    const auto* active = findActiveProfileConst();
    if (!active) {
        return false;
    }
    const std::string id = toStdString(ruleId);
    for (const auto& r : active->rules) {
        if (r.id != id) {
            continue;
        }
        for (const auto& a : r.actions) {
            if (automation::actionRequiresPreviewApproval(a.actionType)) {
                const QJsonObject p = parseJsonObj(a.paramsJson);
                scriptPreviewRuleId_ = ruleId;
                scriptPreviewRuleName_ = toQString(r.name);
                scriptPreviewCode_ = p.value(QStringLiteral("script")).toString();
                scriptPreviewSha256_ = toQString(automation::computeActionContentSha256(a));
                scriptPreviewOpen_ = true;
                emit scriptPreviewChanged();
                return true;
            }
        }
    }
    setStatus(QStringLiteral("Rule does not contain a PowerShell script requiring preview."), true);
    return false;
}

bool AutomationViewModel::confirmScriptApproval() {
    if (!scriptPreviewOpen_ || scriptPreviewRuleId_.isEmpty()) {
        return false;
    }
    auto* active = findActiveProfileMutable();
    if (!active) {
        cancelScriptPreview();
        return false;
    }

    const std::string id = toStdString(scriptPreviewRuleId_);
    bool approved = false;
    for (auto& r : active->rules) {
        if (r.id != id) {
            continue;
        }
        for (auto& a : r.actions) {
            if (automation::actionRequiresPreviewApproval(a.actionType)) {
                // Verify content did not change since preview opened
                const QString liveSha = toQString(automation::computeActionContentSha256(a));
                if (liveSha != scriptPreviewSha256_) {
                    setStatus(QStringLiteral("Script content changed during preview; please review again."), true);
                    cancelScriptPreview();
                    return false;
                }
                automation::approveActionContent(a);
                approved = true;
            }
        }
        if (approved) {
            r.requiresReview = false;
            r.enabled = true;
        }
        break;
    }

    const QString approvedName = scriptPreviewRuleName_;
    cancelScriptPreview();

    if (!approved) {
        return false;
    }
    (void)saveProfilesToDisk();
    rebuildVariants();
    syncActiveProfileToEngine();
    appendLogEntryOnUiThread(
        QStringLiteral("info"),
        QStringLiteral("approval"),
        QStringLiteral("Approved script content for rule '%1'.").arg(approvedName));
    setStatus(QStringLiteral("Approved and enabled rule '%1'.").arg(approvedName), false);
    return true;
}

void AutomationViewModel::cancelScriptPreview() {
    if (!scriptPreviewOpen_) {
        return;
    }
    scriptPreviewOpen_ = false;
    scriptPreviewRuleId_.clear();
    scriptPreviewRuleName_.clear();
    scriptPreviewCode_.clear();
    scriptPreviewSha256_.clear();
    emit scriptPreviewChanged();
}

bool AutomationViewModel::startEngine() {
    if (!engine_) {
        return false;
    }
    syncActiveProfileToEngine();
    if (engine_->isRunning()) {
        engineRunning_ = true;
        emit runtimeStateChanged();
        return true;
    }
    auto res = engine_->start();
    if (!res && res.error().code != ErrorCode::AlreadyRunning) {
        setStatus(toQString(res.error().message), true);
        return false;
    }
    engineRunning_ = engine_->isRunning();
    emit runtimeStateChanged();
    appendLogEntryOnUiThread(QStringLiteral("info"), QStringLiteral("engine"), QStringLiteral("Automation engine started."));
    return true;
}

void AutomationViewModel::stopEngine() {
    if (!engine_) {
        return;
    }
    stopRunningActions();
    engine_->stop();
    engineRunning_ = false;
    actionExecuting_ = false;
    emit runtimeStateChanged();
    appendLogEntryOnUiThread(QStringLiteral("info"), QStringLiteral("engine"), QStringLiteral("Automation engine stopped."));
}

bool AutomationViewModel::runRuleNow(const QString& ruleId) {
    if (shutDown_ || !engine_) {
        return false;
    }
    const auto* active = findActiveProfileConst();
    if (!active) {
        return false;
    }
    const std::string id = toStdString(ruleId);
    const automation::AutomationRule* found = nullptr;
    for (const auto& r : active->rules) {
        if (r.id == id) {
            found = &r;
            break;
        }
    }
    if (!found) {
        setStatus(QStringLiteral("Automation rule not found."), true);
        return false;
    }
    if (found->requiresReview) {
        setStatus(QStringLiteral("Rule '%1' requires script preview approval before running.").arg(toQString(found->name)), true);
        return false;
    }

    syncActiveProfileToEngine();
    joinRunWorker();
    manualRunStop_ = std::stop_source{};
    auto stopTok = manualRunStop_.get_token();
    auto eng = engine_;
    auto alive = alive_;

    actionExecuting_ = true;
    emit runtimeStateChanged();

    runWorker_ = std::jthread([this, eng = std::move(eng), alive = std::move(alive), id, stopTok]() {
        auto res = eng->executeRuleSync(id, stopTok);
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        const bool ok = res.hasValue();
        const QString msg = ok
            ? (res.value().cancelled
                   ? QStringLiteral("Rule execution stopped.")
                   : (res.value().actionsFailed > 0
                          ? QStringLiteral("Rule finished with errors: %1").arg(toQString(res.value().lastError))
                          : QStringLiteral("Rule executed successfully.")))
            : toQString(res.error().message);
        const bool isErr = !ok || res.value().actionsFailed > 0;
        QMetaObject::invokeMethod(
            this,
            [this, alive, msg, isErr]() {
                if (!alive->load(std::memory_order_acquire)) {
                    return;
                }
                actionExecuting_ = false;
                emit runtimeStateChanged();
                setStatus(msg, isErr);
            },
            Qt::QueuedConnection);
    });
    return true;
}

void AutomationViewModel::stopRunningActions() {
    manualRunStop_.request_stop();
    if (engine_) {
        engine_->stopRunningActions();
    }
    appendLogEntryOnUiThread(QStringLiteral("warn"), QStringLiteral("console"), QStringLiteral("Stop requested for active actions."));
}

void AutomationViewModel::clearLogs() {
    if (logEntries_.isEmpty()) {
        return;
    }
    logEntries_.clear();
    emit logsChanged();
}

void AutomationViewModel::syncActiveProfileToEngine() {
    if (!engine_) {
        return;
    }
    const bool wasRunning = engine_->isRunning();
    if (wasRunning) {
        engine_->stop();
    }
    if (const auto* active = findActiveProfileConst()) {
        engine_->setProfile(*active);
    }
    rebuildTriggersForActiveProfile();
    if (wasRunning) {
        (void)engine_->start();
        engineRunning_ = engine_->isRunning();
        emit runtimeStateChanged();
    }
}

void AutomationViewModel::rebuildTriggersForActiveProfile() {
    if (!engine_) {
        return;
    }
    engine_->clearTriggers();
    const auto* active = findActiveProfileConst();
    if (!active || !active->enabled) {
        return;
    }

    for (const auto& r : active->rules) {
        if (!r.enabled || r.requiresReview) {
            continue;
        }
        const QJsonObject p = parseJsonObj(r.triggerParamsJson);
        if (r.triggerType == "hotkey" && hotkeyBackendFactory_) {
            const std::string hk = toStdString(p.value(QStringLiteral("hotkey")).toString());
            if (!hk.empty()) {
                auto trig = std::make_shared<automation::HotkeyTrigger>(
                    r.id, hk, hotkeyBackendFactory_(), recursionGuard_);
                (void)engine_->registerTrigger(r.id, std::move(trig));
            }
        } else if (r.triggerType == "process" && processAdapter_) {
            automation::ProcessTriggerConfig cfg;
            cfg.ruleId = r.id;
            cfg.targetProcessName = toStdString(p.value(QStringLiteral("processName")).toString());
            cfg.mode = (p.value(QStringLiteral("mode")).toString(QStringLiteral("start")) == QStringLiteral("exit"))
                ? automation::ProcessTriggerMode::OnExit
                : automation::ProcessTriggerMode::OnStart;
            if (!cfg.targetProcessName.empty()) {
                auto trig = std::make_shared<automation::ProcessTrigger>(std::move(cfg), processAdapter_);
                (void)engine_->registerTrigger(r.id, std::move(trig));
            }
        } else if (r.triggerType == "power" && powerMonitor_) {
            automation::PowerTriggerConfig cfg;
            cfg.ruleId = r.id;
            cfg.targetState = (p.value(QStringLiteral("targetState")).toString(QStringLiteral("ac")) == QStringLiteral("battery"))
                ? automation::PowerLineState::Battery
                : automation::PowerLineState::AcPluggedIn;
            auto trig = std::make_shared<automation::PowerTrigger>(std::move(cfg), powerMonitor_);
            (void)engine_->registerTrigger(r.id, std::move(trig));
        } else if (r.triggerType == "sensor_threshold" && telemetryHub_) {
            automation::SensorThresholdConfig cfg;
            cfg.ruleId = r.id;
            cfg.sensorId = toStdString(p.value(QStringLiteral("sensorId")).toString());
            cfg.direction = (p.value(QStringLiteral("direction")).toString(QStringLiteral("above")) == QStringLiteral("below"))
                ? automation::ThresholdDirection::BelowOrEqual
                : automation::ThresholdDirection::AboveOrEqual;
            cfg.triggerThreshold = p.value(QStringLiteral("triggerThreshold")).toDouble(85.0);
            cfg.resetThreshold = p.value(QStringLiteral("resetThreshold")).toDouble(75.0);
            cfg.debounce = std::chrono::milliseconds(std::clamp(p.value(QStringLiteral("debounceMs")).toInt(2000), 0, 60000));
            if (!cfg.sensorId.empty()) {
                auto trig = std::make_shared<automation::SensorThresholdTrigger>(std::move(cfg), telemetryHub_);
                (void)engine_->registerTrigger(r.id, std::move(trig));
            }
        }
    }
}

void AutomationViewModel::rebuildVariants() {
    QVariantList profList;
    profList.reserve(static_cast<qsizetype>(profiles_.size()));
    int foundIdx = 0;
    for (size_t i = 0; i < profiles_.size(); ++i) {
        const auto& p = profiles_[i];
        if (toQString(p.id) == activeProfileId_) {
            foundIdx = static_cast<int>(i);
        }
        QVariantMap pm;
        pm.insert(QStringLiteral("id"), toQString(p.id));
        pm.insert(QStringLiteral("value"), toQString(p.id));
        pm.insert(QStringLiteral("label"), toQString(p.name));
        pm.insert(QStringLiteral("name"), toQString(p.name));
        pm.insert(QStringLiteral("enabled"), p.enabled);
        pm.insert(QStringLiteral("ruleCount"), static_cast<int>(p.rules.size()));
        profList.append(pm);
    }

    profilesVariant_ = std::move(profList);
    activeProfileIndex_ = foundIdx;

    QVariantList ruleList;
    if (const auto* active = findActiveProfileConst()) {
        activeProfileName_ = toQString(active->name);
        activeProfileEnabled_ = active->enabled;
        ruleList.reserve(static_cast<qsizetype>(active->rules.size()));
        for (const auto& r : active->rules) {
            const ActionConfig firstAct = r.actions.empty() ? ActionConfig{} : r.actions.front();
            const bool isPs = automation::actionRequiresPreviewApproval(firstAct.actionType);
            const bool isApproved = !isPs || automation::isActionContentApproved(firstAct);

            QVariantMap rm;
            rm.insert(QStringLiteral("id"), toQString(r.id));
            rm.insert(QStringLiteral("name"), toQString(r.name));
            rm.insert(QStringLiteral("enabled"), r.enabled);
            rm.insert(QStringLiteral("requiresReview"), r.requiresReview || !isApproved);
            rm.insert(QStringLiteral("triggerType"), toQString(r.triggerType));
            rm.insert(QStringLiteral("triggerParamsJson"), toQString(r.triggerParamsJson));
            rm.insert(QStringLiteral("triggerSummary"), triggerSummaryFor(r));
            rm.insert(QStringLiteral("actionType"), toQString(firstAct.actionType));
            rm.insert(QStringLiteral("actionParamsJson"), toQString(firstAct.paramsJson));
            rm.insert(QStringLiteral("actionSummary"), actionSummaryFor(firstAct));
            rm.insert(QStringLiteral("cooldownMs"), static_cast<int>(r.cooldownMs));
            rm.insert(QStringLiteral("timeoutMs"), static_cast<int>(firstAct.timeoutMs));
            rm.insert(QStringLiteral("isPowerShell"), isPs);
            rm.insert(QStringLiteral("approved"), isApproved);
            rm.insert(QStringLiteral("approvedSha256"), toQString(firstAct.approvedContentSha256));
            ruleList.append(rm);
        }
    } else {
        activeProfileName_.clear();
        activeProfileEnabled_ = false;
    }
    rulesVariant_ = std::move(ruleList);

    emit profilesChanged();
    emit rulesChanged();
}

void AutomationViewModel::appendLogEntryOnUiThread(
    const QString& level,
    const QString& source,
    const QString& message) {
    QVariantMap row;
    row.insert(QStringLiteral("time"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")));
    row.insert(QStringLiteral("level"), level);
    row.insert(QStringLiteral("source"), source);
    row.insert(QStringLiteral("message"), message);
    logEntries_.append(row);
    while (logEntries_.size() > kMaxConsoleEntries) {
        logEntries_.removeFirst();
    }
    emit logsChanged();
}

void AutomationViewModel::setStatus(QString msg, bool isError) {
    if (statusMessage_ == msg && statusIsError_ == isError) {
        return;
    }
    statusMessage_ = std::move(msg);
    statusIsError_ = isError;
    emit statusChanged();
}

} // namespace lcc::app
