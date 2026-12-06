#include "GamingViewModel.hpp"

#include "lcc/services/Logger.hpp"

#include <QColor>
#include <QDateTime>
#include <QMetaObject>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace lcc::app {

namespace {

QString sourceToLabel(GameSource src) {
    switch (src) {
        case GameSource::Steam:     return QStringLiteral("Steam");
        case GameSource::Epic:      return QStringLiteral("Epic Games");
        case GameSource::XboxStore: return QStringLiteral("Xbox Store");
        case GameSource::Manual:    return QStringLiteral("Custom");
    }
    return QStringLiteral("Custom");
}

QString priorityToKey(const std::optional<ProcessPriority>& p) {
    if (!p.has_value()) {
        return QStringLiteral("unchanged");
    }
    switch (*p) {
        case ProcessPriority::Idle:        return QStringLiteral("idle");
        case ProcessPriority::BelowNormal: return QStringLiteral("below_normal");
        case ProcessPriority::Normal:      return QStringLiteral("normal");
        case ProcessPriority::AboveNormal: return QStringLiteral("above_normal");
        case ProcessPriority::High:        return QStringLiteral("high");
    }
    return QStringLiteral("unchanged");
}

std::optional<ProcessPriority> priorityFromKey(const QString& key) {
    const QString low = key.trimmed().toLower();
    if (low == QLatin1String("idle")) return ProcessPriority::Idle;
    if (low == QLatin1String("below_normal")) return ProcessPriority::BelowNormal;
    if (low == QLatin1String("normal")) return ProcessPriority::Normal;
    if (low == QLatin1String("above_normal")) return ProcessPriority::AboveNormal;
    if (low == QLatin1String("high")) return ProcessPriority::High;
    return std::nullopt;
}

QString hudPositionToKey(HudPosition pos) {
    switch (pos) {
        case HudPosition::TopLeft:     return QStringLiteral("top_left");
        case HudPosition::TopRight:    return QStringLiteral("top_right");
        case HudPosition::BottomLeft:  return QStringLiteral("bottom_left");
        case HudPosition::BottomRight: return QStringLiteral("bottom_right");
    }
    return QStringLiteral("top_left");
}

HudPosition hudPositionFromKey(const QString& key) {
    const QString low = key.trimmed().toLower();
    if (low == QLatin1String("top_right")) return HudPosition::TopRight;
    if (low == QLatin1String("bottom_left")) return HudPosition::BottomLeft;
    if (low == QLatin1String("bottom_right")) return HudPosition::BottomRight;
    return HudPosition::TopLeft;
}

QString formatDurationText(int64_t totalSeconds) {
    if (totalSeconds <= 0) {
        return QStringLiteral("0m");
    }
    const int64_t hours = totalSeconds / 3600;
    const int64_t mins = (totalSeconds % 3600) / 60;
    const int64_t secs = totalSeconds % 60;
    if (hours > 0) {
        return QStringLiteral("%1h %2m").arg(hours).arg(mins);
    }
    if (mins > 0) {
        return QStringLiteral("%1m %2s").arg(mins).arg(secs);
    }
    return QStringLiteral("%1s").arg(secs);
}

QString formatMetricOrUnavailable(double value, int decimals, const QString& suffix) {
    if (!std::isfinite(value)) {
        return QStringLiteral("--");
    }
    return QString::number(value, 'f', decimals) + suffix;
}

QString formatTimestampShort(int64_t utcMs) {
    if (utcMs <= 0) {
        return QStringLiteral("--");
    }
    return QDateTime::fromMSecsSinceEpoch(utcMs).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

QString formatPresentMonHumanStatus(const gaming::PresentMonStatus& st) {
    switch (st.availability) {
        case gaming::PresentMonAvailability::Available:
            return QStringLiteral("PresentMon Active");
        case gaming::PresentMonAvailability::DllMissing:
            return QStringLiteral("Unavailable (PresentMon not installed)");
        case gaming::PresentMonAvailability::ServiceNotRunning:
            return QStringLiteral("Unavailable (PresentMon service stopped)");
        case gaming::PresentMonAvailability::AccessDenied:
            return QStringLiteral("Unavailable (Performance Log Users required)");
        case gaming::PresentMonAvailability::SessionError:
            return QStringLiteral("Unavailable (ETW session error)");
    }
    return QStringLiteral("Unavailable");
}

nlohmann::json serializeProfileJson(const gaming::GamingProfileConfig& cfg) {
    nlohmann::json j = {
        {"profileId", cfg.profileId},
        {"name", cfg.name},
        {"hud", {
            {"enabled", cfg.hud.enabled},
            {"position", hudPositionToKey(cfg.hud.position).toStdString()},
            {"opacity", cfg.hud.opacity},
            {"showCpu", cfg.hud.showCpu},
            {"showGpu", cfg.hud.showGpu},
            {"showRam", cfg.hud.showRam},
            {"showFps", cfg.hud.showFps},
            {"showSessionTimer", cfg.hud.showSessionTimer},
        }},
    };
    if (cfg.powerPlanGuid.has_value() && !cfg.powerPlanGuid->empty()) {
        j["powerPlanGuid"] = *cfg.powerPlanGuid;
    }
    if (cfg.audioVolumeScalar.has_value()) {
        j["audioVolumeScalar"] = *cfg.audioVolumeScalar;
    }
    if (cfg.audioMuted.has_value()) {
        j["audioMuted"] = *cfg.audioMuted;
    }
    if (cfg.gameProcessPriority.has_value()) {
        j["gameProcessPriority"] = priorityToKey(cfg.gameProcessPriority).toStdString();
    }
    return j;
}

} // namespace

GamingViewModel::GamingViewModel(
    std::shared_ptr<gaming::GameDetector> detector,
    std::shared_ptr<gaming::GameProfileLifecycle> lifecycle,
    std::shared_ptr<gaming::GameSessionAnalytics> analytics,
    std::shared_ptr<IGameOverlayHost> overlayHost,
    std::filesystem::path storagePath,
    std::shared_ptr<automation::IPowerPlanAdapter> powerPlanAdapter,
    std::shared_ptr<automation::IAudioAdapter> audioAdapter,
    std::shared_ptr<ITelemetryHub> telemetryHub,
    QObject* parent)
    : QObject(parent)
    , detector_(std::move(detector))
    , lifecycle_(std::move(lifecycle))
    , analytics_(std::move(analytics))
    , overlayHost_(std::move(overlayHost))
    , storagePath_(std::move(storagePath))
    , powerPlanAdapter_(std::move(powerPlanAdapter))
    , audioAdapter_(std::move(audioAdapter))
    , telemetryHub_(std::move(telemetryHub)) {
    hudTimer_.setInterval(500); // 2 Hz HUD & session sampling cadence
    connect(&hudTimer_, &QTimer::timeout, this, &GamingViewModel::updateHudTick);
}

GamingViewModel::~GamingViewModel() {
    shutdown();
}

void GamingViewModel::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    alive_->store(false, std::memory_order_release);

    hudTimer_.stop();
    joinDiscoveryWorker();

    if (detector_) {
        detector_->stopWatching();
    }
    detectorRunning_ = false;

    if (overlayHost_ && overlayHost_->isVisible()) {
        overlayHost_->hide();
    }
    hudPreviewVisible_ = false;

    if (lifecycle_) {
        (void)lifecycle_->shutdown();
    }
    profileActive_ = false;
    activeGameCount_ = 0;
}

void GamingViewModel::joinDiscoveryWorker() {
    if (discoveryWorker_.joinable()) {
        discoveryWorker_.request_stop();
        discoveryWorker_.join();
    }
}

void GamingViewModel::setStatus(QString msg, bool isError) {
    statusMessage_ = std::move(msg);
    statusIsError_ = isError;
    emit statusChanged();
}

bool GamingViewModel::loadState() {
    manualGames_.clear();
    profilesByGameId_.clear();

    std::error_code ec;
    if (!storagePath_.empty() && std::filesystem::exists(storagePath_, ec)) {
        std::ifstream ifs(storagePath_, std::ios::binary);
        if (ifs.is_open()) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            try {
                const auto root = nlohmann::json::parse(oss.str());
                if (root.contains("manualGames") && root["manualGames"].is_array()) {
                    for (const auto& item : root["manualGames"]) {
                        if (!item.is_object()) continue;
                        GameEntry g;
                        g.id = item.value("id", std::string{});
                        g.title = item.value("title", std::string{});
                        g.source = GameSource::Manual;
                        g.installDir = item.value("installDir", std::string{});
                        g.profileId = item.value("profileId", g.id);
                        if (item.contains("executablePaths") && item["executablePaths"].is_array()) {
                            for (const auto& exe : item["executablePaths"]) {
                                if (exe.is_string() && !exe.get<std::string>().empty()) {
                                    g.executablePaths.push_back(exe.get<std::string>());
                                }
                            }
                        }
                        if (!g.id.empty() && !g.title.empty() && !g.executablePaths.empty()) {
                            manualGames_.push_back(std::move(g));
                        }
                    }
                }
                if (root.contains("profiles") && root["profiles"].is_object()) {
                    for (const auto& [gameId, profJson] : root["profiles"].items()) {
                        auto parsedRes = gaming::GameProfileLifecycle::parseProfileConfigJson(profJson.dump());
                        if (parsedRes) {
                            auto cfg = std::move(parsedRes).value();
                            if (profJson.contains("hud") && profJson["hud"].is_object()) {
                                cfg.hud.position = hudPositionFromKey(
                                    QString::fromStdString(profJson["hud"].value("position", std::string{"top_left"})));
                            }
                            profilesByGameId_[gameId] = cfg;
                            if (lifecycle_) {
                                (void)lifecycle_->registerProfile(cfg);
                            }
                        }
                    }
                }
            } catch (const std::exception&) {
                const auto bakPath = std::filesystem::path(storagePath_.wstring() + L".corrupt.bak");
                std::filesystem::remove(bakPath, ec);
                std::filesystem::rename(storagePath_, bakPath, ec);
                setStatus(QStringLiteral("Corrupt gaming.json backed up to .corrupt.bak; starting fresh."), true);
            }
        }
    }

    if (detector_) {
        detector_->setManualGames(manualGames_);
    }

    refreshSystemOptions();
    rebuildGamesVariant();
    refreshAnalytics();
    syncRuntimeStateFromLifecycle();
    return true;
}

bool GamingViewModel::saveStateToDisk() const {
    if (storagePath_.empty()) {
        return true;
    }

    nlohmann::json root = {
        {"schemaVersion", 1},
        {"manualGames", nlohmann::json::array()},
        {"profiles", nlohmann::json::object()},
    };

    for (const auto& g : manualGames_) {
        root["manualGames"].push_back({
            {"id", g.id},
            {"title", g.title},
            {"installDir", g.installDir},
            {"executablePaths", g.executablePaths},
            {"profileId", g.profileId},
        });
    }

    for (const auto& [gameId, cfg] : profilesByGameId_) {
        root["profiles"][gameId] = serializeProfileJson(cfg);
    }

    std::error_code ec;
    if (storagePath_.has_parent_path()) {
        std::filesystem::create_directories(storagePath_.parent_path(), ec);
    }

    const auto tmpPath = std::filesystem::path(storagePath_.wstring() + L".tmp");
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        const std::string dumped = root.dump(2);
        ofs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
        ofs.flush();
        if (!ofs.good()) {
            return false;
        }
    }

    std::filesystem::rename(tmpPath, storagePath_, ec);
    if (ec) {
        std::filesystem::remove(storagePath_, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, storagePath_, ec);
        return !ec;
    }
    return true;
}

void GamingViewModel::refreshSystemOptions() {
    powerPlansVariant_.clear();
    {
        QVariantMap noneOpt;
        noneOpt.insert(QStringLiteral("guid"), QString());
        noneOpt.insert(QStringLiteral("label"), QStringLiteral("Keep current plan"));
        noneOpt.insert(QStringLiteral("text"), QStringLiteral("Keep current plan"));
        powerPlansVariant_.push_back(noneOpt);
    }
    if (powerPlanAdapter_) {
        auto plansRes = powerPlanAdapter_->listPowerPlans();
        if (plansRes) {
            for (const auto& p : plansRes.value()) {
                QVariantMap m;
                m.insert(QStringLiteral("guid"), QString::fromUtf8(p.guid));
                const QString label = QString::fromUtf8(p.friendlyName);
                m.insert(QStringLiteral("label"), label);
                m.insert(QStringLiteral("text"), label);
                powerPlansVariant_.push_back(m);
            }
        }
    }

    audioEndpointsVariant_.clear();
    if (audioAdapter_) {
        auto epsRes = audioAdapter_->listActiveEndpoints(automation::AudioDataFlow::Render);
        if (epsRes) {
            for (const auto& ep : epsRes.value()) {
                QVariantMap m;
                m.insert(QStringLiteral("deviceId"), QString::fromUtf8(ep.deviceId));
                m.insert(QStringLiteral("name"), QString::fromUtf8(ep.friendlyName));
                m.insert(QStringLiteral("isDefault"), ep.isDefaultConsole);
                audioEndpointsVariant_.push_back(m);
            }
        }
    }

    emit optionsChanged();
}

void GamingViewModel::refreshLibrary() {
    if (!detector_ || shutDown_) {
        rebuildGamesVariant();
        return;
    }

    joinDiscoveryWorker();
    busy_ = true;
    emit runtimeStateChanged();

    auto aliveToken = alive_;
    auto det = detector_;
    discoveryWorker_ = std::jthread([this, aliveToken, det](std::stop_token) {
        auto res = det->discoverInstalledGames();
        std::vector<GameEntry> found;
        QString errMsg;
        if (res) {
            found = std::move(res).value();
        } else {
            errMsg = QString::fromUtf8(res.error().message);
        }

        if (!aliveToken->load(std::memory_order_acquire)) {
            return;
        }

        QMetaObject::invokeMethod(
            this,
            [this, aliveToken, found = std::move(found), errMsg = std::move(errMsg)]() mutable {
                if (!aliveToken->load(std::memory_order_acquire) || shutDown_) {
                    return;
                }
                discoveredGames_.clear();
                for (auto& g : found) {
                    if (g.source != GameSource::Manual) {
                        discoveredGames_.push_back(std::move(g));
                    }
                }
                busy_ = false;
                rebuildGamesVariant();
                emit runtimeStateChanged();
                if (!errMsg.isEmpty()) {
                    setStatus(errMsg, true);
                } else {
                    setStatus(
                        QStringLiteral("Library refreshed (%1 games).")
                            .arg(gamesVariant_.size()),
                        false);
                }
            },
            Qt::QueuedConnection);
    });
}

void GamingViewModel::refreshAnalytics() {
    perGameStats_.clear();
    recentSessionsVariant_.clear();
    sessionChartSeriesVariant_.clear();

    if (analytics_) {
        const auto pmStatus = analytics_->presentMonStatus();
        presentMonAvailable_ = (pmStatus.availability == gaming::PresentMonAvailability::Available);
        presentMonStatusText_ = formatPresentMonHumanStatus(pmStatus);

        auto globalRes = analytics_->computeGlobalSummary();
        if (globalRes) {
            const auto& g = globalRes.value();
            QVariantMap gm;
            gm.insert(QStringLiteral("totalGamesPlayed"), static_cast<qulonglong>(g.totalGamesPlayed));
            gm.insert(QStringLiteral("totalSessions"), static_cast<qulonglong>(g.totalSessions));
            gm.insert(QStringLiteral("interruptedSessions"), static_cast<qulonglong>(g.interruptedSessions));
            gm.insert(QStringLiteral("totalPlaytimeText"), formatDurationText(g.totalPlaytimeSeconds));
            gm.insert(QStringLiteral("avgFpsText"), formatMetricOrUnavailable(g.avgFps, 0, QStringLiteral(" FPS")));
            gm.insert(QStringLiteral("onePercentLowText"), formatMetricOrUnavailable(g.onePercentLowFps, 0, QStringLiteral(" FPS")));
            gm.insert(QStringLiteral("avgFrametimeText"), formatMetricOrUnavailable(g.avgFrametimeMs, 1, QStringLiteral(" ms")));
            gm.insert(QStringLiteral("p99FrametimeText"), formatMetricOrUnavailable(g.p99FrametimeMs, 1, QStringLiteral(" ms")));
            gm.insert(QStringLiteral("avgCpuTempText"), formatMetricOrUnavailable(g.avgCpuTempC, 0, QStringLiteral(" °C")));
            gm.insert(QStringLiteral("avgGpuTempText"), formatMetricOrUnavailable(g.avgGpuTempC, 0, QStringLiteral(" °C")));
            gm.insert(QStringLiteral("avgCpuLoadText"), formatMetricOrUnavailable(g.avgCpuPercent, 0, QStringLiteral("%")));
            gm.insert(QStringLiteral("avgGpuLoadText"), formatMetricOrUnavailable(g.avgGpuPercent, 0, QStringLiteral("%")));
            globalSummaryVariant_ = std::move(gm);

            for (const auto& pg : g.perGame) {
                perGameStats_[pg.gameId] = pg;
            }
        }

        auto recentRes = analytics_->recentSessions(30u, std::nullopt);
        if (recentRes) {
            QVariantList gpuTempPoints;
            QVariantList cpuTempPoints;
            const auto& rows = recentRes.value();

            for (const auto& rec : rows) {
                QVariantMap m;
                m.insert(QStringLiteral("id"), static_cast<qlonglong>(rec.id));
                m.insert(QStringLiteral("gameId"), QString::fromUtf8(rec.gameId));
                m.insert(QStringLiteral("gameTitle"), QString::fromUtf8(rec.gameTitle));
                m.insert(QStringLiteral("startedText"), formatTimestampShort(rec.startedUtcMs));
                m.insert(QStringLiteral("durationText"), formatDurationText(rec.durationSeconds));
                m.insert(QStringLiteral("interrupted"), rec.interrupted);
                m.insert(QStringLiteral("profileId"), QString::fromUtf8(rec.summary.profileId));
                m.insert(QStringLiteral("fpsAvailable"), rec.summary.fpsAvailable);
                m.insert(QStringLiteral("avgFpsText"), formatMetricOrUnavailable(rec.summary.avgFps, 0, QStringLiteral(" FPS")));
                m.insert(QStringLiteral("onePercentLowText"), formatMetricOrUnavailable(rec.summary.onePercentLowFps, 0, QStringLiteral(" FPS")));
                m.insert(QStringLiteral("avgFrametimeText"), formatMetricOrUnavailable(rec.summary.avgFrametimeMs, 1, QStringLiteral(" ms")));
                m.insert(QStringLiteral("p99FrametimeText"), formatMetricOrUnavailable(rec.summary.p99FrametimeMs, 1, QStringLiteral(" ms")));
                m.insert(QStringLiteral("avgCpuTempText"), formatMetricOrUnavailable(rec.summary.avgCpuTempC, 0, QStringLiteral(" °C")));
                m.insert(QStringLiteral("avgGpuTempText"), formatMetricOrUnavailable(rec.summary.avgGpuTempC, 0, QStringLiteral(" °C")));
                m.insert(QStringLiteral("avgCpuLoadText"), formatMetricOrUnavailable(rec.summary.avgCpuPercent, 0, QStringLiteral("%")));
                m.insert(QStringLiteral("avgGpuLoadText"), formatMetricOrUnavailable(rec.summary.avgGpuPercent, 0, QStringLiteral("%")));
                m.insert(QStringLiteral("presentMonStatus"), QString::fromUtf8(rec.summary.presentMonStatus));
                recentSessionsVariant_.push_back(m);
            }

            // Build chronological chart series (oldest -> newest) for LccLineChart
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
                if (std::isfinite(it->summary.avgGpuTempC)) {
                    gpuTempPoints.push_back(it->summary.avgGpuTempC);
                }
                if (std::isfinite(it->summary.avgCpuTempC)) {
                    cpuTempPoints.push_back(it->summary.avgCpuTempC);
                }
            }
            if (!gpuTempPoints.isEmpty()) {
                QVariantMap s;
                s.insert(QStringLiteral("name"), QStringLiteral("GPU °C"));
                s.insert(QStringLiteral("color"), QColor(QStringLiteral("#3B82F6")));
                s.insert(QStringLiteral("values"), gpuTempPoints);
                sessionChartSeriesVariant_.push_back(s);
            }
            if (!cpuTempPoints.isEmpty()) {
                QVariantMap s;
                s.insert(QStringLiteral("name"), QStringLiteral("CPU °C"));
                s.insert(QStringLiteral("color"), QColor(QStringLiteral("#22C55E")));
                s.insert(QStringLiteral("values"), cpuTempPoints);
                sessionChartSeriesVariant_.push_back(s);
            }
        }
    } else {
        presentMonAvailable_ = false;
        presentMonStatusText_ = QStringLiteral("Unavailable");
        globalSummaryVariant_ = {
            {QStringLiteral("totalGamesPlayed"), 0},
            {QStringLiteral("totalSessions"), 0},
            {QStringLiteral("interruptedSessions"), 0},
            {QStringLiteral("totalPlaytimeText"), QStringLiteral("0m")},
            {QStringLiteral("avgFpsText"), QStringLiteral("--")},
            {QStringLiteral("onePercentLowText"), QStringLiteral("--")},
            {QStringLiteral("avgFrametimeText"), QStringLiteral("--")},
            {QStringLiteral("p99FrametimeText"), QStringLiteral("--")},
            {QStringLiteral("avgCpuTempText"), QStringLiteral("--")},
            {QStringLiteral("avgGpuTempText"), QStringLiteral("--")},
            {QStringLiteral("avgCpuLoadText"), QStringLiteral("--")},
            {QStringLiteral("avgGpuLoadText"), QStringLiteral("--")},
        };
    }

    rebuildGamesVariant();
    emit analyticsChanged();
}

void GamingViewModel::rebuildGamesVariant() {
    std::vector<GameEntry> combined;
    std::unordered_set<std::string> seen;

    for (const auto& g : manualGames_) {
        if (seen.insert(g.id).second) {
            combined.push_back(g);
        }
    }
    for (const auto& g : discoveredGames_) {
        if (seen.insert(g.id).second) {
            combined.push_back(g);
        }
    }

    std::unordered_set<std::string> activeIds;
    if (lifecycle_) {
        for (const auto& id : lifecycle_->activeGameIds()) {
            activeIds.insert(id);
        }
    }

    gamesVariant_.clear();
    for (const auto& g : combined) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromUtf8(g.id));
        m.insert(QStringLiteral("title"), QString::fromUtf8(g.title));
        m.insert(QStringLiteral("source"), sourceToLabel(g.source));
        m.insert(QStringLiteral("installDir"), QString::fromUtf8(g.installDir));
        m.insert(QStringLiteral("isManual"), g.source == GameSource::Manual);
        m.insert(QStringLiteral("isActive"), activeIds.contains(g.id));
        m.insert(QStringLiteral("hasProfile"), profilesByGameId_.contains(g.id));
        const QString primaryExe = g.executablePaths.empty()
            ? QString()
            : QString::fromUtf8(g.executablePaths.front());
        m.insert(QStringLiteral("primaryExecutable"), primaryExe);

        if (auto it = perGameStats_.find(g.id); it != perGameStats_.end()) {
            m.insert(QStringLiteral("sessionCount"), static_cast<qulonglong>(it->second.sessionCount));
            m.insert(QStringLiteral("totalPlaytimeText"), formatDurationText(it->second.totalPlaytimeSeconds));
            m.insert(QStringLiteral("avgFpsText"), formatMetricOrUnavailable(it->second.avgFps, 0, QStringLiteral(" FPS")));
        } else {
            m.insert(QStringLiteral("sessionCount"), 0);
            m.insert(QStringLiteral("totalPlaytimeText"), QStringLiteral("0m"));
            m.insert(QStringLiteral("avgFpsText"), QStringLiteral("--"));
        }

        gamesVariant_.push_back(m);
    }

    emit gamesChanged();

    // Maintain valid selection
    if (selectedGameId_.isEmpty() && !combined.empty()) {
        selectGame(QString::fromUtf8(combined.front().id));
    } else if (!selectedGameId_.isEmpty()) {
        const std::string selUtf8 = selectedGameId_.toStdString();
        const bool stillExists = std::any_of(combined.begin(), combined.end(), [&](const GameEntry& e) {
            return e.id == selUtf8;
        });
        if (!stillExists) {
            if (!combined.empty()) {
                selectGame(QString::fromUtf8(combined.front().id));
            } else {
                selectGame(QString());
            }
        }
    }
}

void GamingViewModel::selectGame(const QString& gameId) {
    selectedGameId_ = gameId;
    selectedGameTitle_.clear();
    selectedGameSource_.clear();
    selectedGameInstallDir_.clear();
    selectedGameExecutables_.clear();
    selectedGameIsManual_ = false;

    const std::string targetId = gameId.toStdString();
    auto findIn = [&](const std::vector<GameEntry>& list) -> const GameEntry* {
        for (const auto& g : list) {
            if (g.id == targetId) return &g;
        }
        return nullptr;
    };

    const GameEntry* found = findIn(manualGames_);
    if (!found) {
        found = findIn(discoveredGames_);
    }

    if (found) {
        selectedGameTitle_ = QString::fromUtf8(found->title);
        selectedGameSource_ = sourceToLabel(found->source);
        selectedGameInstallDir_ = QString::fromUtf8(found->installDir);
        selectedGameIsManual_ = (found->source == GameSource::Manual);
        QStringList exes;
        for (const auto& exe : found->executablePaths) {
            exes.push_back(QString::fromUtf8(exe));
        }
        selectedGameExecutables_ = exes.join(QStringLiteral(", "));
    }

    emit selectionChanged();
    loadProfileIntoEditor(selectedGameId_);
}

void GamingViewModel::loadProfileIntoEditor(const QString& gameId) {
    editPowerPlanGuid_.clear();
    editApplyAudioVolume_ = false;
    editAudioVolumePercent_ = 80;
    editApplyAudioMute_ = false;
    editAudioMuted_ = false;
    editProcessPriority_ = QStringLiteral("unchanged");
    editHudEnabled_ = false;
    editHudPosition_ = QStringLiteral("top_left");
    editHudOpacity_ = 0.85;
    editHudShowCpu_ = true;
    editHudShowGpu_ = true;
    editHudShowRam_ = true;
    editHudShowFps_ = false;
    editHudShowSessionTimer_ = true;

    const auto it = profilesByGameId_.find(gameId.toStdString());
    if (it != profilesByGameId_.end()) {
        const auto& cfg = it->second;
        if (cfg.powerPlanGuid.has_value()) {
            editPowerPlanGuid_ = QString::fromUtf8(*cfg.powerPlanGuid);
        }
        if (cfg.audioVolumeScalar.has_value()) {
            editApplyAudioVolume_ = true;
            editAudioVolumePercent_ = std::clamp(
                static_cast<int>(std::lround(*cfg.audioVolumeScalar * 100.0f)), 0, 100);
        }
        if (cfg.audioMuted.has_value()) {
            editApplyAudioMute_ = true;
            editAudioMuted_ = *cfg.audioMuted;
        }
        editProcessPriority_ = priorityToKey(cfg.gameProcessPriority);
        editHudEnabled_ = cfg.hud.enabled;
        editHudPosition_ = hudPositionToKey(cfg.hud.position);
        editHudOpacity_ = cfg.hud.opacity;
        editHudShowCpu_ = cfg.hud.showCpu;
        editHudShowGpu_ = cfg.hud.showGpu;
        editHudShowRam_ = cfg.hud.showRam;
        editHudShowFps_ = cfg.hud.showFps;
        editHudShowSessionTimer_ = cfg.hud.showSessionTimer;
    }

    emit profileEditorChanged();
}

bool GamingViewModel::addCustomGame(
    const QString& title,
    const QString& executablePath,
    const QString& installDir) {
    const QString trimmedTitle = title.trimmed();
    const QString trimmedExe = executablePath.trimmed();
    const QString trimmedDir = installDir.trimmed();

    if (trimmedTitle.isEmpty() || trimmedExe.isEmpty()) {
        setStatus(QStringLiteral("Game title and executable path are required."), true);
        return false;
    }
    if (!trimmedExe.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        setStatus(QStringLiteral("Executable path must point to a .exe binary."), true);
        return false;
    }

    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    GameEntry entry;
    entry.id = "manual:" + std::to_string(stamp) + "_" + std::to_string(manualGames_.size() + 1u);
    entry.title = trimmedTitle.toStdString();
    entry.source = GameSource::Manual;
    entry.executablePaths = {trimmedExe.toStdString()};
    if (!trimmedDir.isEmpty()) {
        entry.installDir = trimmedDir.toStdString();
    } else {
        const std::filesystem::path p(
            std::u8string(reinterpret_cast<const char8_t*>(entry.executablePaths.front().data()),
                          entry.executablePaths.front().size()));
        if (p.has_parent_path()) {
            const auto u8 = p.parent_path().u8string();
            entry.installDir.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
        }
    }
    entry.profileId = entry.id;

    if (detector_) {
        auto addRes = detector_->addManualGame(entry);
        if (!addRes) {
            setStatus(QString::fromUtf8(addRes.error().message), true);
            return false;
        }
    }

    const QString newId = QString::fromUtf8(entry.id);
    manualGames_.push_back(std::move(entry));
    (void)saveStateToDisk();
    rebuildGamesVariant();
    selectGame(newId);
    setStatus(QStringLiteral("Added custom game '%1'.").arg(trimmedTitle), false);
    return true;
}

bool GamingViewModel::removeCustomGame(const QString& gameId) {
    const std::string targetId = gameId.toStdString();
    const auto oldSize = manualGames_.size();
    manualGames_.erase(
        std::remove_if(manualGames_.begin(), manualGames_.end(), [&](const GameEntry& g) {
            return g.id == targetId;
        }),
        manualGames_.end());

    if (manualGames_.size() == oldSize) {
        setStatus(QStringLiteral("Only custom game entries can be removed."), true);
        return false;
    }

    profilesByGameId_.erase(targetId);
    if (detector_) {
        (void)detector_->removeManualGame(targetId);
    }

    (void)saveStateToDisk();
    rebuildGamesVariant();
    setStatus(QStringLiteral("Removed custom game."), false);
    return true;
}

bool GamingViewModel::saveSelectedGameProfile(
    const QString& powerPlanGuid,
    bool applyAudioVolume,
    int audioVolumePercent,
    bool applyAudioMute,
    bool audioMuted,
    const QString& processPriority,
    bool hudEnabled,
    const QString& hudPosition,
    double hudOpacity,
    bool hudShowCpu,
    bool hudShowGpu,
    bool hudShowRam,
    bool hudShowFps,
    bool hudShowSessionTimer) {
    if (selectedGameId_.isEmpty()) {
        setStatus(QStringLiteral("Select a game before saving its profile."), true);
        return false;
    }

    gaming::GamingProfileConfig cfg;
    cfg.profileId = selectedGameId_.toStdString();
    cfg.name = selectedGameTitle_.isEmpty() ? cfg.profileId : selectedGameTitle_.toStdString();

    const QString trimmedGuid = powerPlanGuid.trimmed();
    if (!trimmedGuid.isEmpty()) {
        cfg.powerPlanGuid = trimmedGuid.toStdString();
    }

    // RS-09 VERIFIED (DECIDED): public WASAPI volume/mute only, zero default device switching!
    if (applyAudioVolume) {
        cfg.audioVolumeScalar = static_cast<float>(std::clamp(audioVolumePercent, 0, 100)) / 100.0f;
    }
    if (applyAudioMute) {
        cfg.audioMuted = audioMuted;
    }

    if (processPriority.trimmed().compare(QStringLiteral("realtime"), Qt::CaseInsensitive) == 0) {
        setStatus(QStringLiteral("Realtime process priority is prohibited for system stability."), true);
        return false;
    }
    cfg.gameProcessPriority = priorityFromKey(processPriority);

    cfg.hud.enabled = hudEnabled;
    cfg.hud.position = hudPositionFromKey(hudPosition);
    cfg.hud.opacity = std::clamp(hudOpacity, 0.2, 1.0);
    cfg.hud.showCpu = hudShowCpu;
    cfg.hud.showGpu = hudShowGpu;
    cfg.hud.showRam = hudShowRam;
    cfg.hud.showFps = hudShowFps;
    cfg.hud.showSessionTimer = hudShowSessionTimer;

    auto validRes = gaming::GameProfileLifecycle::validateProfileConfig(cfg);
    if (!validRes) {
        setStatus(QString::fromUtf8(validRes.error().message), true);
        return false;
    }

    if (lifecycle_) {
        auto regRes = lifecycle_->registerProfile(cfg);
        if (!regRes) {
            setStatus(QString::fromUtf8(regRes.error().message), true);
            return false;
        }
    }

    profilesByGameId_[cfg.profileId] = cfg;
    (void)saveStateToDisk();
    loadProfileIntoEditor(selectedGameId_);
    rebuildGamesVariant();
    setStatus(QStringLiteral("Saved gaming profile for '%1'.").arg(selectedGameTitle_), false);
    return true;
}

bool GamingViewModel::startDetector() {
    if (!detector_) {
        setStatus(QStringLiteral("Game detector service is unavailable."), true);
        return false;
    }
    if (detectorRunning_) {
        return true;
    }

    auto aliveToken = alive_;
    auto lc = lifecycle_;
    auto res = detector_->startWatching([this, aliveToken, lc](const GameSessionEvent& ev) {
        if (lc) {
            (void)lc->onGameEvent(ev);
        }
        if (!aliveToken->load(std::memory_order_acquire)) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, aliveToken, ev]() {
                if (!aliveToken->load(std::memory_order_acquire) || shutDown_) {
                    return;
                }
                if (ev.type == GameSessionEventType::Started) {
                    sessionStartEpochMs_ = ev.utcTimestampMs;
                    if (!hudTimer_.isActive()) {
                        hudTimer_.start();
                    }
                }
                syncRuntimeStateFromLifecycle();
                refreshAnalytics();
            },
            Qt::QueuedConnection);
    });

    if (!res) {
        setStatus(QString::fromUtf8(res.error().message), true);
        return false;
    }

    detectorRunning_ = true;
    emit runtimeStateChanged();
    setStatus(QStringLiteral("Game detection watcher started."), false);
    return true;
}

void GamingViewModel::stopDetector() {
    if (detector_) {
        detector_->stopWatching();
    }
    detectorRunning_ = false;
    emit runtimeStateChanged();
    setStatus(QStringLiteral("Game detection watcher stopped."), false);
}

bool GamingViewModel::activateProfileForSelectedGame() {
    if (!lifecycle_ || selectedGameId_.isEmpty()) {
        setStatus(QStringLiteral("Select a game to activate its profile."), true);
        return false;
    }

    const std::string targetId = selectedGameId_.toStdString();
    auto profIt = profilesByGameId_.find(targetId);
    if (profIt == profilesByGameId_.end()) {
        setStatus(QStringLiteral("Save a profile for this game before activating."), true);
        return false;
    }

    GameEntry entry;
    entry.id = targetId;
    entry.title = selectedGameTitle_.toStdString();
    entry.profileId = targetId;

    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    sessionStartEpochMs_ = nowMs;

    GameSessionEvent ev;
    ev.game = entry;
    ev.type = GameSessionEventType::Started;
    ev.rootPid = 0u;
    ev.creationTimeFileTime = 0u;
    ev.utcTimestampMs = nowMs;

    auto res = lifecycle_->onGameEvent(ev);
    if (!res) {
        setStatus(QString::fromUtf8(res.error().message), true);
        return false;
    }

    if (!hudTimer_.isActive()) {
        hudTimer_.start();
    }
    syncRuntimeStateFromLifecycle();
    refreshAnalytics();
    setStatus(QStringLiteral("Activated gaming profile for '%1'.").arg(selectedGameTitle_), false);
    return true;
}

bool GamingViewModel::deactivateActiveProfile() {
    if (!lifecycle_) {
        return false;
    }
    auto res = lifecycle_->deactivateActiveProfile();
    if (!res) {
        setStatus(QString::fromUtf8(res.error().message), true);
        return false;
    }

    if (!hudPreviewVisible_) {
        hudTimer_.stop();
    }
    syncRuntimeStateFromLifecycle();
    refreshAnalytics();
    setStatus(QStringLiteral("Gaming profile deactivated and desktop settings restored."), false);
    return true;
}

void GamingViewModel::toggleHudPreview() {
    if (!overlayHost_) {
        setStatus(QStringLiteral("HUD overlay host is unavailable."), true);
        return;
    }

    if (hudPreviewVisible_ || overlayHost_->isVisible()) {
        overlayHost_->hide();
        hudPreviewVisible_ = false;
        if (!profileActive_) {
            hudTimer_.stop();
        }
        emit runtimeStateChanged();
        setStatus(QStringLiteral("HUD preview hidden."), false);
        return;
    }

    HudConfig cfg;
    cfg.enabled = true;
    cfg.position = hudPositionFromKey(editHudPosition_);
    cfg.opacity = std::clamp(editHudOpacity_, 0.2, 1.0);
    cfg.showCpu = editHudShowCpu_;
    cfg.showGpu = editHudShowGpu_;
    cfg.showRam = editHudShowRam_;
    cfg.showFps = editHudShowFps_;
    cfg.showSessionTimer = editHudShowSessionTimer_;

    auto res = overlayHost_->show(cfg);
    if (!res) {
        setStatus(QString::fromUtf8(res.error().message), true);
        return;
    }

    hudPreviewVisible_ = true;
    overlayHost_->updateMetrics(captureCurrentHudSnapshot());
    if (!hudTimer_.isActive()) {
        hudTimer_.start();
    }
    emit runtimeStateChanged();
    setStatus(QStringLiteral("Borderless click-through HUD preview active (2 Hz)."), false);
}

void GamingViewModel::handleHudStateFromLifecycle(bool enabled, const HudConfig& config) {
    auto aliveToken = alive_;
    QMetaObject::invokeMethod(
        this,
        [this, aliveToken, enabled, config]() {
            if (!aliveToken->load(std::memory_order_acquire) || shutDown_ || !overlayHost_) {
                return;
            }
            if (enabled && config.enabled) {
                (void)overlayHost_->show(config);
                overlayHost_->updateMetrics(captureCurrentHudSnapshot());
                hudPreviewVisible_ = overlayHost_->isVisible();
                if (!hudTimer_.isActive()) {
                    hudTimer_.start();
                }
            } else {
                overlayHost_->hide();
                hudPreviewVisible_ = false;
            }
            emit runtimeStateChanged();
        },
        Qt::QueuedConnection);
}

void GamingViewModel::syncRuntimeStateFromLifecycle() {
    if (lifecycle_) {
        profileActive_ = lifecycle_->isProfileActive();
        activeGameCount_ = static_cast<int>(lifecycle_->activeGameCount());
        if (auto eff = lifecycle_->currentEffectiveProfile()) {
            activeProfileName_ = QString::fromUtf8(eff->name);
        } else {
            activeProfileName_.clear();
        }
    } else {
        profileActive_ = false;
        activeGameCount_ = 0;
        activeProfileName_.clear();
    }
    if (overlayHost_) {
        hudPreviewVisible_ = overlayHost_->isVisible();
    }
    rebuildGamesVariant();
    emit runtimeStateChanged();
}

HudMetricsSnapshot GamingViewModel::captureCurrentHudSnapshot() const {
    HudMetricsSnapshot snap;
    if (telemetryHub_) {
        if (auto s = telemetryHub_->latest("cpu.pdh.utilization"); s && std::isfinite(s->value)) {
            snap.cpuPercent = s->value;
        }
        if (auto s = telemetryHub_->latest("cpu.bridge.package_temp"); s && std::isfinite(s->value)) {
            snap.cpuTempC = s->value;
            snap.cpuTempValid = true;
        }
        if (auto s = telemetryHub_->latest("gpu.nvml.0.utilization.gpu"); s && std::isfinite(s->value)) {
            snap.gpuPercent = s->value;
        } else if (auto pdh = telemetryHub_->latest("gpu.pdh.utilization"); pdh && std::isfinite(pdh->value)) {
            snap.gpuPercent = pdh->value;
        }
        if (auto s = telemetryHub_->latest("gpu.nvml.0.temp"); s && std::isfinite(s->value)) {
            snap.gpuTempC = s->value;
            snap.gpuTempValid = true;
        }
        if (auto s = telemetryHub_->latest("gpu.nvml.0.clock.graphics"); s && std::isfinite(s->value) && s->value > 0.0) {
            snap.gpuClockMhz = static_cast<uint32_t>(std::lround(s->value));
        }
        if (auto s = telemetryHub_->latest("memory.winapi.used_mb"); s && std::isfinite(s->value)) {
            snap.ramUsedGb = s->value / 1024.0;
        }
    }

    if (sessionStartEpochMs_ > 0) {
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        snap.sessionElapsedSeconds = std::max<int64_t>(0, (nowMs - sessionStartEpochMs_) / 1000);
    }
    return snap;
}

void GamingViewModel::updateHudTick() {
    if (shutDown_) {
        return;
    }
    if (lifecycle_ && lifecycle_->isProfileActive()) {
        lifecycle_->sampleActiveSessions();
    }
    if (overlayHost_ && overlayHost_->isVisible()) {
        overlayHost_->updateMetrics(captureCurrentHudSnapshot());
    }
}

} // namespace lcc::app
