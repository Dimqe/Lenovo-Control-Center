#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/IGameDetector.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/Result.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lcc::gaming {

struct GameDetectorConfig {
    std::vector<std::filesystem::path> steamRoots;
    std::vector<std::filesystem::path> epicManifestDirs;
    bool useDefaultLibraryRootsIfEmpty{true};
    bool enableCuratedSignatures{true};
    std::chrono::milliseconds pollInterval{500};
    std::chrono::milliseconds exitGracePeriod{10000}; // 10s anti-false-exit grace period (ARCHITECTURE.md §9.3)
};

struct ActiveGameSessionInfo {
    GameEntry game;
    uint32_t rootPid{0};
    uint64_t rootCreationTimeFileTime{0};
    int64_t startedUtcMs{0};
    bool inExitGracePeriod{false};
    bool isForeground{false};
    size_t activeProcessCount{0};
};

/// Layer 3 Game Detector implementing frozen `IGameDetector`.
///
/// Capabilities:
/// - Auto-discovers Steam (VDF/ACF) and Epic (`.item`) installed games, merges
///   user-configured manual entries (`executablePaths` array), and optionally
///   matches curated well-known game executable signatures.
/// - Reuses injected `IProcessAdapter` (e.g., `ProcessWin32Adapter`) with strict
///   `(PID + CreationTime)` identity tracking to prevent PID reuse races.
/// - Tracks launcher -> child process handoff via `executablePaths`, `installDir`,
///   and `parentPid` lineage with a configurable `10s` grace period (anti-false-exit).
/// - Guarantees callback invocation outside internal mutexes and deadlock-free
///   re-entrant `stopWatching()` from inside callbacks.
class GameDetector final : public IGameDetector {
public:
    using ForegroundPidProvider = std::function<std::optional<uint32_t>()>;
    using SteadyClockProvider = std::function<std::chrono::steady_clock::time_point()>;
    using UtcClockProvider = std::function<int64_t()>;

    explicit GameDetector(
        std::shared_ptr<IProcessAdapter> processAdapter,
        GameDetectorConfig config = {},
        ForegroundPidProvider foregroundPidProvider = {},
        SteadyClockProvider steadyClock = {},
        UtcClockProvider utcClock = {});

    ~GameDetector() override;

    GameDetector(const GameDetector&) = delete;
    GameDetector& operator=(const GameDetector&) = delete;

    // IGameDetector (Frozen)
    [[nodiscard]] Result<std::vector<GameEntry>> discoverInstalledGames() override;
    [[nodiscard]] Result<void> startWatching(std::function<void(const GameSessionEvent&)> cb) override;
    void stopWatching() override;

    // Manual / custom game catalog management
    [[nodiscard]] Result<void> addManualGame(GameEntry entry);
    [[nodiscard]] Result<void> removeManualGame(std::string_view gameId);
    void setManualGames(std::vector<GameEntry> entries);

    /// Replaces the currently known discovered catalog (useful for tests or external refresh).
    void setDiscoveredGames(std::vector<GameEntry> entries);

    /// Returns merged catalog (discovered + manual + curated if enabled).
    [[nodiscard]] std::vector<GameEntry> catalogSnapshot() const;

    /// Returns currently active detected game sessions.
    [[nodiscard]] std::vector<ActiveGameSessionInfo> activeSessions() const;

    /// Returns the game ID owning the current foreground process, if any.
    [[nodiscard]] std::optional<std::string> foregroundGameId() const;

    /// Performs a single deterministic detection poll cycle against `IProcessAdapter`,
    /// dispatching any resulting `Started` / `Exited` events to the registered callback
    /// (outside internal mutexes). Safe to call in unit tests without starting the thread.
    [[nodiscard]] Result<std::vector<GameSessionEvent>> pollOnce();

    /// Returns the built-in curated game signature entries (well-known game binaries).
    [[nodiscard]] static std::vector<GameEntry> curatedGameSignatures();

private:
    struct ProcessKey {
        uint32_t pid{0};
        uint64_t creationTimeFileTime{0};

        bool operator==(const ProcessKey& other) const noexcept = default;
    };

    struct ProcessKeyHash {
        size_t operator()(const ProcessKey& k) const noexcept {
            const size_t h1 = std::hash<uint32_t>{}(k.pid);
            const size_t h2 = std::hash<uint64_t>{}(k.creationTimeFileTime);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
        }
    };

    struct TrackedSession {
        GameEntry game;
        uint32_t rootPid{0};
        uint64_t rootCreationTimeFileTime{0};
        int64_t startedUtcMs{0};
        std::unordered_set<ProcessKey, ProcessKeyHash> liveProcesses;
        std::unordered_set<uint32_t> lineagePids; // live + recently exited PIDs for launcher->child handoff
        std::optional<std::chrono::steady_clock::time_point> graceDeadline;
        bool isForeground{false};
    };

    [[nodiscard]] std::vector<GameEntry> buildEffectiveCatalogLocked() const;
    [[nodiscard]] std::optional<size_t> matchProcessToCatalog(
        const ProcessInfo& proc,
        const std::vector<GameEntry>& catalog) const;
    [[nodiscard]] std::chrono::steady_clock::time_point nowSteady() const;
    [[nodiscard]] int64_t nowUtcMs() const;
    void workerLoop(std::stop_token stopToken);

    std::shared_ptr<IProcessAdapter> processAdapter_;
    GameDetectorConfig config_;
    ForegroundPidProvider foregroundPidProvider_;
    SteadyClockProvider steadyClock_;
    UtcClockProvider utcClock_;

    mutable std::mutex mutex_;
    std::vector<GameEntry> discoveredGames_;
    std::vector<GameEntry> manualGames_;
    std::unordered_map<std::string, TrackedSession> activeSessions_;
    std::optional<std::string> foregroundGameId_;

    std::function<void(const GameSessionEvent&)> callback_;
    std::atomic<bool> watching_{false};
    std::atomic<bool> stopRequested_{false};
    std::jthread worker_;
    std::thread::id workerThreadId_{};
    std::condition_variable wakeCv_;

    std::mutex callbackMutex_;
    std::condition_variable callbackCv_;
    uint32_t inFlightCallbacks_{0};
    std::thread::id activeCallbackThreadId_{};
};

} // namespace lcc::gaming
