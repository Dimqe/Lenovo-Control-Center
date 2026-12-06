#include "GameDetector.hpp"

#include "EpicManifestParser.hpp"
#include "SteamLibraryParser.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

namespace lcc::gaming {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string normalizePathForCompare(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '/') {
            out.push_back('\\');
        } else {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    while (out.size() > 3u && out.back() == '\\') {
        out.pop_back();
    }
    return out;
}

std::string extractBasenameLower(std::string_view pathOrName) {
    const size_t pos = pathOrName.find_last_of("\\/");
    const std::string_view base = (pos == std::string_view::npos) ? pathOrName : pathOrName.substr(pos + 1u);
    return toLowerAscii(base);
}

bool hasPathSeparator(std::string_view s) noexcept {
    return s.find('\\') != std::string_view::npos || s.find('/') != std::string_view::npos;
}

bool isPathStrictlyInsideDir(std::string_view normalizedFilePath, std::string_view normalizedDir) noexcept {
    if (normalizedDir.empty() || normalizedFilePath.size() <= normalizedDir.size()) {
        return false;
    }
    if (normalizedFilePath.compare(0, normalizedDir.size(), normalizedDir) != 0) {
        return false;
    }
    return normalizedFilePath[normalizedDir.size()] == '\\';
}

} // namespace

GameDetector::GameDetector(
    std::shared_ptr<IProcessAdapter> processAdapter,
    GameDetectorConfig config,
    ForegroundPidProvider foregroundPidProvider,
    SteadyClockProvider steadyClock,
    UtcClockProvider utcClock)
    : processAdapter_(std::move(processAdapter))
    , config_(std::move(config))
    , foregroundPidProvider_(std::move(foregroundPidProvider))
    , steadyClock_(std::move(steadyClock))
    , utcClock_(std::move(utcClock)) {}

GameDetector::~GameDetector() {
    stopWatching();
    if (worker_.joinable()) {
        if (worker_.get_id() != std::this_thread::get_id()) {
            worker_.join();
        } else {
            worker_.detach();
        }
    }
}

std::vector<GameEntry> GameDetector::curatedGameSignatures() {
    auto makeCurated = [](std::string id, std::string title, std::vector<std::string> exes) {
        GameEntry e;
        e.id = std::move(id);
        e.title = std::move(title);
        e.source = GameSource::Manual;
        e.executablePaths = std::move(exes);
        return e;
    };

    return {
        makeCurated("curated:cs2", "Counter-Strike 2", {"cs2.exe"}),
        makeCurated("curated:dota2", "Dota 2", {"dota2.exe"}),
        makeCurated("curated:cyberpunk2077", "Cyberpunk 2077", {"Cyberpunk2077.exe", "REDprelauncher.exe"}),
        makeCurated("curated:witcher3", "The Witcher 3: Wild Hunt", {"witcher3.exe"}),
        makeCurated("curated:eldenring", "Elden Ring", {"eldenring.exe"}),
        makeCurated("curated:bg3", "Baldur's Gate 3", {"bg3.exe", "bg3_dx11.exe", "LariLauncher.exe"}),
        makeCurated("curated:valorant", "VALORANT", {"VALORANT-Win64-Shipping.exe"}),
        makeCurated("curated:fortnite", "Fortnite", {"FortniteClient-Win64-Shipping.exe"}),
        makeCurated("curated:apex", "Apex Legends", {"r5apex.exe", "r5apex_dx12.exe"}),
        makeCurated("curated:overwatch2", "Overwatch 2", {"Overwatch.exe"}),
        makeCurated("curated:gtav", "Grand Theft Auto V", {"GTA5.exe", "PlayGTAV.exe"}),
        makeCurated("curated:rdr2", "Red Dead Redemption 2", {"RDR2.exe"}),
        makeCurated("curated:helldivers2", "HELLDIVERS 2", {"helldivers2.exe"}),
        makeCurated("curated:starfield", "Starfield", {"Starfield.exe"}),
        makeCurated("curated:lol", "League of Legends", {"League of Legends.exe"}),
    };
}

Result<std::vector<GameEntry>> GameDetector::discoverInstalledGames() {
    std::vector<std::filesystem::path> steamRoots = config_.steamRoots;
    if (steamRoots.empty() && config_.useDefaultLibraryRootsIfEmpty) {
        steamRoots = SteamLibraryParser::defaultSteamRoots();
    }

    std::vector<std::filesystem::path> epicDirs = config_.epicManifestDirs;
    if (epicDirs.empty() && config_.useDefaultLibraryRootsIfEmpty) {
        epicDirs = EpicManifestParser::defaultManifestDirectories();
    }

    std::vector<GameEntry> discovered;
    std::unordered_set<std::string> seenIds;

    auto steamRes = SteamLibraryParser::discoverGames(steamRoots);
    if (steamRes) {
        for (auto& g : steamRes.value()) {
            if (seenIds.insert(g.id).second) {
                discovered.push_back(std::move(g));
            }
        }
    }

    auto epicRes = EpicManifestParser::discoverGames(epicDirs);
    if (epicRes) {
        for (auto& g : epicRes.value()) {
            if (seenIds.insert(g.id).second) {
                discovered.push_back(std::move(g));
            }
        }
    }

    std::vector<GameEntry> merged;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        discoveredGames_ = std::move(discovered);
        // Return installed + manual games (curated entries are runtime fallback matchers
        // and should not clutter the user's "installed games" list unless actually installed/added).
        merged = discoveredGames_;
        for (const auto& m : manualGames_) {
            if (seenIds.insert(m.id).second) {
                merged.push_back(m);
            }
        }
    }

    std::sort(merged.begin(), merged.end(), [](const GameEntry& a, const GameEntry& b) {
        return toLowerAscii(a.title) < toLowerAscii(b.title);
    });

    return Result<std::vector<GameEntry>>::ok(std::move(merged));
}

Result<void> GameDetector::addManualGame(GameEntry entry) {
    if (entry.id.empty() || entry.title.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Manual game entry must have non-empty id and title.",
            .win32Error = 0,
            .context = "GameDetector::addManualGame",
        });
    }
    if (entry.executablePaths.empty() && entry.installDir.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Manual game entry must specify at least one executablePath or installDir.",
            .win32Error = 0,
            .context = "GameDetector::addManualGame",
        });
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(manualGames_.begin(), manualGames_.end(), [&](const GameEntry& existing) {
        return existing.id == entry.id;
    });
    if (it != manualGames_.end()) {
        *it = std::move(entry);
    } else {
        manualGames_.push_back(std::move(entry));
    }
    return Result<void>::ok();
}

Result<void> GameDetector::removeManualGame(std::string_view gameId) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto oldSize = manualGames_.size();
    manualGames_.erase(
        std::remove_if(manualGames_.begin(), manualGames_.end(), [&](const GameEntry& e) {
            return e.id == gameId;
        }),
        manualGames_.end());
    if (manualGames_.size() == oldSize) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Manual game entry not found: " + std::string(gameId),
            .win32Error = 0,
            .context = "GameDetector::removeManualGame",
        });
    }
    return Result<void>::ok();
}

void GameDetector::setManualGames(std::vector<GameEntry> entries) {
    std::lock_guard<std::mutex> lock(mutex_);
    manualGames_ = std::move(entries);
}

void GameDetector::setDiscoveredGames(std::vector<GameEntry> entries) {
    std::lock_guard<std::mutex> lock(mutex_);
    discoveredGames_ = std::move(entries);
}

std::vector<GameEntry> GameDetector::buildEffectiveCatalogLocked() const {
    // Priority order: manual entries first, then discovered (Steam/Epic), then curated fallback signatures.
    std::vector<GameEntry> catalog;
    catalog.reserve(manualGames_.size() + discoveredGames_.size() + 16u);
    std::unordered_set<std::string> seenIds;

    for (const auto& g : manualGames_) {
        if (seenIds.insert(g.id).second) {
            catalog.push_back(g);
        }
    }
    for (const auto& g : discoveredGames_) {
        if (seenIds.insert(g.id).second) {
            catalog.push_back(g);
        }
    }
    if (config_.enableCuratedSignatures) {
        for (auto& g : curatedGameSignatures()) {
            if (seenIds.insert(g.id).second) {
                catalog.push_back(std::move(g));
            }
        }
    }
    return catalog;
}

std::vector<GameEntry> GameDetector::catalogSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return buildEffectiveCatalogLocked();
}

std::vector<ActiveGameSessionInfo> GameDetector::activeSessions() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ActiveGameSessionInfo> out;
    out.reserve(activeSessions_.size());
    for (const auto& [id, sess] : activeSessions_) {
        ActiveGameSessionInfo info;
        info.game = sess.game;
        info.rootPid = sess.rootPid;
        info.rootCreationTimeFileTime = sess.rootCreationTimeFileTime;
        info.startedUtcMs = sess.startedUtcMs;
        info.inExitGracePeriod = sess.graceDeadline.has_value();
        info.isForeground = sess.isForeground;
        info.activeProcessCount = sess.liveProcesses.size();
        out.push_back(std::move(info));
    }
    return out;
}

std::optional<std::string> GameDetector::foregroundGameId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return foregroundGameId_;
}

std::optional<size_t> GameDetector::matchProcessToCatalog(
    const ProcessInfo& proc,
    const std::vector<GameEntry>& catalog) const {
    if (proc.pid == 0u || proc.isProtectedCritical) {
        return std::nullopt;
    }

    const std::string procPathNorm = normalizePathForCompare(proc.executablePath);
    const std::string procNameLower = !proc.name.empty()
        ? extractBasenameLower(proc.name)
        : extractBasenameLower(proc.executablePath);

    if (procNameLower.empty() || SteamLibraryParser::isExcludedHelperExecutable(procNameLower)) {
        return std::nullopt;
    }

    // Pass 1: exact full-path executable match (highest specificity)
    if (!procPathNorm.empty()) {
        for (size_t i = 0; i < catalog.size(); ++i) {
            for (const auto& exe : catalog[i].executablePaths) {
                if (hasPathSeparator(exe) && normalizePathForCompare(exe) == procPathNorm) {
                    return i;
                }
            }
        }
    }

    // Pass 2: installDir containment match (handles multi-binary launchers & sub-binaries)
    if (!procPathNorm.empty()) {
        for (size_t i = 0; i < catalog.size(); ++i) {
            if (!catalog[i].installDir.empty()) {
                const std::string dirNorm = normalizePathForCompare(catalog[i].installDir);
                if (isPathStrictlyInsideDir(procPathNorm, dirNorm)) {
                    return i;
                }
            }
        }
    }

    // Pass 3: basename-only executable match (manual basename rules + curated signatures)
    for (size_t i = 0; i < catalog.size(); ++i) {
        for (const auto& exe : catalog[i].executablePaths) {
            if (!hasPathSeparator(exe) && toLowerAscii(exe) == procNameLower) {
                return i;
            }
        }
    }

    return std::nullopt;
}

std::chrono::steady_clock::time_point GameDetector::nowSteady() const {
    if (steadyClock_) {
        return steadyClock_();
    }
    return std::chrono::steady_clock::now();
}

int64_t GameDetector::nowUtcMs() const {
    if (utcClock_) {
        return utcClock_();
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

Result<std::vector<GameSessionEvent>> GameDetector::pollOnce() {
    if (!processAdapter_) {
        return Result<std::vector<GameSessionEvent>>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "ProcessAdapter is not configured for GameDetector.",
            .win32Error = 0,
            .context = "GameDetector::pollOnce",
        });
    }

    auto procRes = processAdapter_->enumerateProcesses();
    if (!procRes) {
        return Result<std::vector<GameSessionEvent>>::err(std::move(procRes).error());
    }
    const auto& processes = procRes.value();

    std::optional<uint32_t> fgPid;
    if (foregroundPidProvider_) {
        fgPid = foregroundPidProvider_();
    }

    const auto nowMono = nowSteady();
    const int64_t nowUtc = nowUtcMs();

    std::vector<GameSessionEvent> eventsToDispatch;
    std::function<void(const GameSessionEvent&)> cbCopy;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::vector<GameEntry> catalog = buildEffectiveCatalogLocked();

        // Map of gameId -> matched live processes during this poll
        struct MatchedProc {
            ProcessInfo info;
            const GameEntry* entry{nullptr};
        };
        std::unordered_map<std::string, std::vector<MatchedProc>> matchedByGame;

        // First: direct matches via executablePaths / installDir / curated signatures
        std::unordered_map<uint32_t, std::string> pidToGameId;
        for (const auto& [gameId, sess] : activeSessions_) {
            for (uint32_t lineagePid : sess.lineagePids) {
                pidToGameId[lineagePid] = gameId;
            }
        }

        // Index live processes by ProcessKey to prevent PID reuse mismatches
        std::unordered_set<ProcessKey, ProcessKeyHash> liveProcessKeys;
        liveProcessKeys.reserve(processes.size());
        for (const auto& p : processes) {
            liveProcessKeys.insert(ProcessKey{p.pid, p.creationTimeFileTime});
        }

        for (const auto& p : processes) {
            if (auto idx = matchProcessToCatalog(p, catalog)) {
                const GameEntry& entry = catalog[*idx];
                matchedByGame[entry.id].push_back(MatchedProc{p, &entry});
                pidToGameId[p.pid] = entry.id;
            }
        }

        // Second: parentPid lineage propagation for child processes spawned by an active
        // game or its recently exited launcher (anti-false-exit Scenario 3).
        // Iterate until fixed point (bounded to 4 hops) to handle launcher -> bootstrapper -> game.
        for (int hop = 0; hop < 4; ++hop) {
            bool addedAny = false;
            for (const auto& p : processes) {
                if (p.pid == 0u || p.parentPid == 0u || p.isProtectedCritical) {
                    continue;
                }
                const std::string base = !p.name.empty()
                    ? extractBasenameLower(p.name)
                    : extractBasenameLower(p.executablePath);
                if (base.empty() || SteamLibraryParser::isExcludedHelperExecutable(base)) {
                    continue;
                }
                if (pidToGameId.find(p.pid) != pidToGameId.end()) {
                    continue;
                }
                if (auto parentIt = pidToGameId.find(p.parentPid); parentIt != pidToGameId.end()) {
                    const std::string& parentGameId = parentIt->second;
                    // Verify PID was not reused by an unrelated older process:
                    // if the active session has a rootCreationTime, a real child must have
                    // creationTimeFileTime >= rootCreationTimeFileTime (when timestamps are populated).
                    if (auto sessIt = activeSessions_.find(parentGameId); sessIt != activeSessions_.end()) {
                        const uint64_t rootCtime = sessIt->second.rootCreationTimeFileTime;
                        if (rootCtime > 0 && p.creationTimeFileTime > 0 && p.creationTimeFileTime < rootCtime) {
                            continue;
                        }
                        matchedByGame[parentGameId].push_back(MatchedProc{p, &sessIt->second.game});
                        pidToGameId[p.pid] = parentGameId;
                        addedAny = true;
                    }
                }
            }
            if (!addedAny) {
                break;
            }
        }

        // Start newly detected sessions and refresh existing sessions with live processes
        std::optional<std::string> newFgGame;
        for (const auto& [gameId, procs] : matchedByGame) {
            if (procs.empty()) {
                continue;
            }

            auto sessIt = activeSessions_.find(gameId);
            if (sessIt == activeSessions_.end()) {
                TrackedSession sess;
                sess.game = *procs.front().entry;
                sess.rootPid = procs.front().info.pid;
                sess.rootCreationTimeFileTime = procs.front().info.creationTimeFileTime;
                sess.startedUtcMs = nowUtc;
                for (const auto& mp : procs) {
                    sess.liveProcesses.insert(ProcessKey{mp.info.pid, mp.info.creationTimeFileTime});
                    sess.lineagePids.insert(mp.info.pid);
                    if (fgPid && mp.info.pid == *fgPid) {
                        sess.isForeground = true;
                        newFgGame = gameId;
                    }
                }

                GameSessionEvent ev;
                ev.game = sess.game;
                ev.type = GameSessionEventType::Started;
                ev.rootPid = sess.rootPid;
                ev.creationTimeFileTime = sess.rootCreationTimeFileTime;
                ev.utcTimestampMs = nowUtc;
                eventsToDispatch.push_back(std::move(ev));

                activeSessions_.emplace(gameId, std::move(sess));
            } else {
                TrackedSession& sess = sessIt->second;
                sess.liveProcesses.clear();
                sess.isForeground = false;
                for (const auto& mp : procs) {
                    sess.liveProcesses.insert(ProcessKey{mp.info.pid, mp.info.creationTimeFileTime});
                    sess.lineagePids.insert(mp.info.pid);
                    if (fgPid && mp.info.pid == *fgPid) {
                        sess.isForeground = true;
                        newFgGame = gameId;
                    }
                }
                // If root process exited and a child took over during grace period, promote child as current root
                const ProcessKey oldRoot{sess.rootPid, sess.rootCreationTimeFileTime};
                if (!sess.liveProcesses.contains(oldRoot)) {
                    sess.rootPid = procs.front().info.pid;
                    sess.rootCreationTimeFileTime = procs.front().info.creationTimeFileTime;
                }
                // Cancel any pending exit grace timer — game is alive!
                sess.graceDeadline.reset();
            }
        }

        // Check active sessions that currently have 0 matching live processes
        std::vector<std::string> expiredSessions;
        for (auto& [gameId, sess] : activeSessions_) {
            if (matchedByGame.find(gameId) != matchedByGame.end()) {
                continue;
            }
            sess.liveProcesses.clear();
            sess.isForeground = false;

            if (!sess.graceDeadline.has_value()) {
                if (config_.exitGracePeriod.count() <= 0) {
                    expiredSessions.push_back(gameId);
                } else {
                    sess.graceDeadline = nowMono + config_.exitGracePeriod;
                }
            } else if (nowMono >= *sess.graceDeadline) {
                expiredSessions.push_back(gameId);
            }
        }

        for (const auto& gameId : expiredSessions) {
            auto it = activeSessions_.find(gameId);
            if (it == activeSessions_.end()) {
                continue;
            }
            GameSessionEvent ev;
            ev.game = it->second.game;
            ev.type = GameSessionEventType::Exited;
            ev.rootPid = it->second.rootPid;
            ev.creationTimeFileTime = it->second.rootCreationTimeFileTime;
            ev.utcTimestampMs = nowUtc;
            eventsToDispatch.push_back(std::move(ev));
            activeSessions_.erase(it);
        }

        foregroundGameId_ = std::move(newFgGame);

        if (!stopRequested_.load(std::memory_order_acquire)) {
            cbCopy = callback_;
        }
    }

    // Dispatch callbacks strictly outside internal mutexes (IGameDetector contract)
    if (cbCopy && !eventsToDispatch.empty()) {
        {
            std::lock_guard<std::mutex> cbLock(callbackMutex_);
            ++inFlightCallbacks_;
            activeCallbackThreadId_ = std::this_thread::get_id();
        }
        struct InFlightGuard {
            std::mutex& m;
            std::condition_variable& cv;
            uint32_t& count;
            std::thread::id& tid;
            ~InFlightGuard() {
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (count > 0u) {
                        --count;
                    }
                    if (count == 0u) {
                        tid = std::thread::id{};
                    }
                }
                cv.notify_all();
            }
        } guard{callbackMutex_, callbackCv_, inFlightCallbacks_, activeCallbackThreadId_};

        for (const auto& ev : eventsToDispatch) {
            if (stopRequested_.load(std::memory_order_acquire)) {
                break;
            }
            cbCopy(ev);
        }
    }

    return Result<std::vector<GameSessionEvent>>::ok(std::move(eventsToDispatch));
}

Result<void> GameDetector::startWatching(std::function<void(const GameSessionEvent&)> cb) {
    if (!cb) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "GameDetector::startWatching requires a non-empty callback.",
            .win32Error = 0,
            .context = "GameDetector::startWatching",
        });
    }
    if (!processAdapter_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "ProcessAdapter is not configured for GameDetector.",
            .win32Error = 0,
            .context = "GameDetector::startWatching",
        });
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (watching_.load(std::memory_order_acquire)) {
        return Result<void>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "GameDetector is already watching.",
            .win32Error = 0,
            .context = "GameDetector::startWatching",
        });
    }

    // Join any prior worker thread that may have finished after a re-entrant stopWatching().
    if (worker_.joinable()) {
        worker_.join();
    }

    callback_ = std::move(cb);
    stopRequested_.store(false, std::memory_order_release);
    watching_.store(true, std::memory_order_release);

    worker_ = std::jthread([this](std::stop_token st) {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            workerThreadId_ = std::this_thread::get_id();
        }
        workerLoop(st);
    });

    return Result<void>::ok();
}

void GameDetector::stopWatching() {
    stopRequested_.store(true, std::memory_order_release);
    watching_.store(false, std::memory_order_release);

    bool calledFromWorker = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback_ = nullptr;
        calledFromWorker = (workerThreadId_ != std::thread::id{} &&
                            std::this_thread::get_id() == workerThreadId_);
        if (worker_.joinable()) {
            worker_.request_stop();
        }
    }
    wakeCv_.notify_all();

    bool calledFromCallbackThread = false;
    {
        std::lock_guard<std::mutex> cbLock(callbackMutex_);
        calledFromCallbackThread = (inFlightCallbacks_ > 0u &&
                                    activeCallbackThreadId_ == std::this_thread::get_id());
    }

    if (calledFromWorker || calledFromCallbackThread) {
        // Re-entrant call from inside callback: MUST NOT self-join/deadlock (IGameDetector contract).
        // The worker loop checks stopRequested_ immediately after the current callback returns and exits.
        return;
    }

    if (worker_.joinable()) {
        worker_.join();
    }

    {
        std::unique_lock<std::mutex> cbLock(callbackMutex_);
        callbackCv_.wait(cbLock, [this]() { return inFlightCallbacks_ == 0u; });
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerThreadId_ = std::thread::id{};
    }
}

void GameDetector::workerLoop(std::stop_token stopToken) {
    const auto interval = (config_.pollInterval.count() > 0)
        ? config_.pollInterval
        : std::chrono::milliseconds{500};

    while (!stopToken.stop_requested() && !stopRequested_.load(std::memory_order_acquire)) {
        (void)pollOnce();

        std::unique_lock<std::mutex> lock(mutex_);
        wakeCv_.wait_for(lock, interval, [this, &stopToken]() {
            return stopToken.stop_requested() || stopRequested_.load(std::memory_order_acquire);
        });
    }
}

} // namespace lcc::gaming
