#pragma once

#include "AutomationInterfaces.hpp"
#include "ProtectedProcessGuard.hpp"
#include "SessionStatsService.hpp"
#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IProcessAdapter.hpp"
#include "lcc/contracts/ITelemetryHub.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace lcc::gaming {

/// Declarative per-game or default gaming profile.
///
/// RS-09 VERIFIED (DECIDED) compliance:
/// - Audio fields control endpoint scalar volume and mute ONLY via public WASAPI
///   (`IMMDeviceEnumerator` + `IAudioEndpointVolume` + `IMMNotificationClient`).
/// - Switching the Windows default audio device (`IPolicyConfig`) is strictly excluded.
struct GamingProfileConfig {
    std::string profileId;
    std::string name;

    std::optional<std::string> powerPlanGuid; // Canonical "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}"

    // Public WASAPI volume/mute target (RS-09). Empty audioDeviceId targets default endpoint.
    std::string audioDeviceId;
    automation::AudioDataFlow audioFlow{automation::AudioDataFlow::Render};
    automation::AudioEndpointRole audioRole{automation::AudioEndpointRole::Console};
    std::optional<float> audioVolumeScalar; // [0.0f, 1.0f]
    std::optional<bool> audioMuted;

    // Optional game process priority boost (Realtime is excluded by ProcessPriority contract)
    std::optional<ProcessPriority> gameProcessPriority;

    // Optional anti-cheat-safe click-through HUD overlay settings
    HudConfig hud;
};

struct AudioSnapshotValue {
    std::string deviceId;
    automation::AudioDataFlow flow{automation::AudioDataFlow::Render};
    automation::AudioEndpointRole role{automation::AudioEndpointRole::Console};
    float volumeScalar{0.0f};
    bool muted{false};
};

struct TrackedProcessPriorityState {
    std::string gameId;
    uint32_t pid{0};
    uint64_t creationTimeFileTime{0};
    ProcessPriority capturedPriority{ProcessPriority::Normal};
    ProcessPriority appliedPriority{ProcessPriority::Normal};
};

struct SnapshotSettingValues {
    std::optional<std::string> powerPlanGuid;
    std::optional<AudioSnapshotValue> audio;
    std::vector<TrackedProcessPriorityState> processPriorities;
};

enum class SnapshotSessionState {
    Active,
    Restored,
    SystemReboot,
    Failed
};

/// Row representation of `pre_game_snapshot` in `lcc.db`.
struct PreGameSnapshotRecord {
    int64_t id{0};
    SnapshotSessionState state{SnapshotSessionState::Active};
    int64_t systemBootTimeMs{0};
    int64_t createdUtcMs{0};
    int64_t updatedUtcMs{0};
    SnapshotSettingValues capturedValues;
    SnapshotSettingValues appliedValues;
    std::vector<std::string> activeGameIds;
};

/// Detailed outcome of a restoration or startup recovery run.
struct RecoveryReport {
    bool recoveredAny{false};
    std::optional<SnapshotSessionState> finalSnapshotState;
    bool rebootDetected{false};

    bool powerPlanRestored{false};
    bool powerPlanSkippedManualOverride{false};

    bool audioRestored{false};
    bool audioSkippedManualOverride{false};

    size_t processPrioritiesRestored{0};
    size_t processPrioritiesSkippedStaleOrDead{0};
    size_t processPrioritiesSkippedReboot{0};
    size_t processPrioritiesSkippedManualOverride{0};

    size_t interruptedSessionsClosed{0};
    std::vector<std::string> warnings;
};

/// Layer 3 persistence abstraction for `pre_game_snapshot` and interrupted `game_sessions`
/// recovery, matching the exact SQLite schema created by `lcc::Database` (`LCC-002`).
class IPreGameSnapshotStore {
public:
    virtual ~IPreGameSnapshotStore() = default;

    [[nodiscard]] virtual Result<int64_t> insertActiveSnapshot(const PreGameSnapshotRecord& record) = 0;
    [[nodiscard]] virtual Result<void> updateSnapshot(const PreGameSnapshotRecord& record) = 0;
    [[nodiscard]] virtual Result<void> markSnapshotState(
        int64_t snapshotId,
        SnapshotSessionState newState,
        int64_t updatedUtcMs) = 0;
    [[nodiscard]] virtual Result<std::vector<PreGameSnapshotRecord>> findActiveSnapshots() const = 0;

    /// Closes any unfinished `game_sessions` rows (`ended_utc_ms IS NULL`) after a crash
    /// or reboot, setting `interrupted = 1` and `ended_utc_ms = fallbackEndedUtcMs`
    /// (clamped >= `started_utc_ms`). Returns the number of closed sessions.
    [[nodiscard]] virtual Result<size_t> closeInterruptedGameSessions(int64_t fallbackEndedUtcMs) = 0;
};

/// SQLite-backed implementation sharing the WAL `lcc.db` schema (`pre_game_snapshot` &
/// `game_sessions`) with 100% parameterized prepared statements.
class SqlitePreGameSnapshotStore final : public IPreGameSnapshotStore {
public:
    explicit SqlitePreGameSnapshotStore(std::filesystem::path dbPath);
    ~SqlitePreGameSnapshotStore() override;

    SqlitePreGameSnapshotStore(const SqlitePreGameSnapshotStore&) = delete;
    SqlitePreGameSnapshotStore& operator=(const SqlitePreGameSnapshotStore&) = delete;

    [[nodiscard]] Result<void> open();
    void close() noexcept;

    [[nodiscard]] Result<int64_t> insertActiveSnapshot(const PreGameSnapshotRecord& record) override;
    [[nodiscard]] Result<void> updateSnapshot(const PreGameSnapshotRecord& record) override;
    [[nodiscard]] Result<void> markSnapshotState(
        int64_t snapshotId,
        SnapshotSessionState newState,
        int64_t updatedUtcMs) override;
    [[nodiscard]] Result<std::vector<PreGameSnapshotRecord>> findActiveSnapshots() const override;
    [[nodiscard]] Result<size_t> closeInterruptedGameSessions(int64_t fallbackEndedUtcMs) override;

private:
    Result<void> openUnlocked();
    void closeUnlocked() noexcept;

    std::filesystem::path dbPath_;
    mutable std::mutex mutex_;
    ::sqlite3* db_{nullptr};
};

struct GameProfileLifecycleDependencies {
    std::shared_ptr<IPreGameSnapshotStore> snapshotStore;
    std::shared_ptr<automation::IPowerPlanAdapter> powerPlanAdapter;
    std::shared_ptr<automation::IAudioAdapter> audioAdapter; // RS-09 public WASAPI only
    std::shared_ptr<IProcessAdapter> processAdapter;
    processes::ProtectedProcessGuard processGuard{0};
    std::shared_ptr<IAuditRepository> auditRepository;

    /// Optional session analytics & telemetry hub (LCC-026). Missing/failing analytics or
    /// PresentMon MUST NEVER break profile activation or restoration.
    std::shared_ptr<GameSessionAnalytics> sessionAnalytics;
    std::shared_ptr<ITelemetryHub> telemetryHub;

    /// Optional HUD state callback (caller marshals to GUI thread for `IGameOverlayHost`).
    /// When `enabled == true`, show HUD with `config`; when `false`, hide HUD.
    std::function<void(bool enabled, const HudConfig& config)> onHudStateChanged;

    /// Returns Windows boot epoch timestamp in UTC milliseconds. Defaults to pure C++20
    /// `system_clock::now() - steady_clock::now().time_since_epoch()`.
    std::function<int64_t()> bootTimeUtcMsProvider;

    /// Returns current UTC timestamp in milliseconds.
    std::function<int64_t()> utcClockMsProvider;
};

/// Transactional Gaming Profile Lifecycle & 6-Scenario Recovery Engine (LCC-025).
///
/// Enforces:
/// 1. Write-ahead SQLite `pre_game_snapshot` BEFORE mutating OS settings (`0 -> 1`).
/// 2. Ref-counted active session stack (`0 -> 1 -> 2 -> 1 -> 0`) + conflicting profile switch.
/// 3. VerifyFirst restoration (`live == appliedValue`): NEVER overwrites manual user changes
///    made during gameplay (uses `kAudioVolumeVerifyEpsilon` for WASAPI float volume).
/// 4. Strict `(PID + CreationTime)` & `ProtectedProcessGuard` checks for process priority.
/// 5. Boot-time comparison on startup: skips stale PID actions on reboot, marks `system_reboot`,
///    restores persistent settings, and closes unfinished `game_sessions` with `interrupted = 1`.
/// 6. Strict RS-09 compliance: only public WASAPI volume/mute, zero `IPolicyConfig` usage.
///
/// Threading: Performs blocking SQLite/OS I/O and MUST NOT be called on the UI thread.
class GameProfileLifecycle final {
public:
    static constexpr int64_t kBootTimeJitterToleranceMs = 5000;

    explicit GameProfileLifecycle(GameProfileLifecycleDependencies deps);
    ~GameProfileLifecycle() = default;

    GameProfileLifecycle(const GameProfileLifecycle&) = delete;
    GameProfileLifecycle& operator=(const GameProfileLifecycle&) = delete;

    /// Validates a GamingProfileConfig (power plan GUID, volume range, RS-09 compliance).
    [[nodiscard]] static Result<void> validateProfileConfig(const GamingProfileConfig& profile);

    /// Parses a JSON profile definition while strictly rejecting forbidden RS-09 default
    /// audio device switching fields (`defaultAudioDevice`, `setDefaultDevice`, etc.).
    [[nodiscard]] static Result<GamingProfileConfig> parseProfileConfigJson(std::string_view jsonText);

    [[nodiscard]] Result<void> registerProfile(GamingProfileConfig profile);
    void setDefaultProfile(GamingProfileConfig profile);
    [[nodiscard]] std::optional<GamingProfileConfig> profileForGame(const GameEntry& game) const;

    /// Startup crash / Windows reboot recovery (Scenarios 1, 2, 5, 6).
    /// Must be invoked on a worker thread during startup before starting `GameDetector`.
    [[nodiscard]] Result<RecoveryReport> recoverOnStartup();

    /// Handles `GameSessionEvent::Started` and `GameSessionEvent::Exited` from `GameDetector`.
    [[nodiscard]] Result<void> onGameEvent(const GameSessionEvent& event);

    /// Manually deactivates the currently active gaming profile while game(s) may still be running.
    [[nodiscard]] Result<RecoveryReport> deactivateActiveProfile();

    /// Switches the active profile to a different (potentially conflicting) profile while keeping
    /// the original pre-game desktop `captured_values_json` intact.
    [[nodiscard]] Result<void> switchActiveProfile(const GamingProfileConfig& newProfile);

    /// Clean app shutdown hook (`ARCHITECTURE.md` §5): synchronously restores all active
    /// settings (VerifyFirst), marks snapshot restored, and hides HUD. Idempotent.
    [[nodiscard]] Result<RecoveryReport> shutdown();

    /// Polls live telemetry (ITelemetryHub) and optional PresentMon frame metrics into
    /// `sessionAnalytics` for all active gaming sessions. No-op if analytics is not wired.
    void sampleActiveSessions();

    [[nodiscard]] bool isProfileActive() const noexcept;
    [[nodiscard]] size_t activeGameCount() const noexcept;
    [[nodiscard]] std::vector<std::string> activeGameIds() const;
    [[nodiscard]] std::optional<GamingProfileConfig> currentEffectiveProfile() const;

    /// Exposed for diagnostics/tests: last restoration report emitted by exit/deactivation/recovery.
    [[nodiscard]] RecoveryReport lastRecoveryReport() const;

private:
    struct ActiveGameFrame {
        GameEntry game;
        uint32_t rootPid{0};
        uint64_t rootCreationTimeFileTime{0};
        GamingProfileConfig profile;
        std::optional<TrackedProcessPriorityState> priorityState;
    };

    [[nodiscard]] int64_t nowUtcMs() const;
    [[nodiscard]] int64_t currentBootTimeUtcMs() const;

    [[nodiscard]] Result<void> ensureBaselineCapturedLocked(
        const GamingProfileConfig& profile,
        SnapshotSettingValues& capturedValues) const;

    [[nodiscard]] Result<void> applyPersistentProfileLocked(
        const GamingProfileConfig& profile,
        bool checkVerifyFirstAgainstPreviousApplied,
        SnapshotSettingValues& appliedValues,
        std::vector<std::string>& warnings);

    void applyGameProcessPriorityLocked(
        ActiveGameFrame& frame,
        SnapshotSettingValues& capturedValues,
        SnapshotSettingValues& appliedValues,
        std::vector<std::string>& warnings);

    void restoreSingleProcessPriorityLocked(
        const TrackedProcessPriorityState& procState,
        bool rebootDetected,
        RecoveryReport& report);

    [[nodiscard]] RecoveryReport restoreSnapshotLocked(
        const PreGameSnapshotRecord& snapshot,
        bool rebootDetected);

    void recordAuditBestEffort(
        std::string_view action,
        std::string_view target,
        std::string_view previousJson,
        std::string_view newJson,
        AuditResult status,
        std::string_view errorMsg) const;

    void notifyHud(bool enabled, const HudConfig& config) const;

    GameProfileLifecycleDependencies deps_;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, GamingProfileConfig> profiles_;
    std::optional<GamingProfileConfig> defaultProfile_;

    std::vector<ActiveGameFrame> sessionStack_;
    std::optional<PreGameSnapshotRecord> activeSnapshot_;
    std::optional<GamingProfileConfig> effectiveProfile_;
    RecoveryReport lastRecoveryReport_;
};

} // namespace lcc::gaming
