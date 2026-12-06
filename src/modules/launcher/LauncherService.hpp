#pragma once

#include "FuzzyFrecencyRanker.hpp"
#include "FrecencyRepository.hpp"
#include "HotkeyManager.hpp"
#include "lcc/contracts/ILauncherProvider.hpp"
#include "lcc/contracts/Result.hpp"
#include "lcc/services/ConfigManager.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lcc::launcher {

struct LauncherIndexStats {
    size_t totalItems{0};
    size_t providerCount{0};
    size_t duplicatesRemoved{0};
    size_t providerErrors{0};
    uint64_t lastRefreshDurationMs{0};
};

struct LauncherIndexSnapshot {
    std::vector<PreprocessedLauncherItem> items;
    std::unordered_map<std::string, size_t> idToIndex;
    std::unordered_map<std::string, std::string> idToProviderId;
    LauncherIndexStats stats;
};

using IndexUpdatedCallback = std::function<void(const LauncherIndexStats&)>;

/// Layer 3 Core Facade for App Launcher (LCC-021 -> consumed by LCC-022 LauncherViewModel).
///
/// Guarantees:
/// - Background asynchronous indexing on `std::jthread` with `std::stop_token` (never blocks UI).
/// - Immutable index snapshots (`std::shared_ptr<const LauncherIndexSnapshot>`) so `search()`
///   runs lock-free against disk I/O in < 15 ms on 5,000+ items.
/// - Deduplicates overlapping items across providers by normalized `(kind, target)`.
/// - Executes items strictly through their owning `ILauncherProvider` (never auto-executes)
///   and persists launch frecency into SQLite (`launcher_frecency`).
/// - Manages configurable global hotkey (`Ctrl+Shift+Space`) and in-window `Ctrl+K`.
class LauncherService final {
public:
    LauncherService(
        std::shared_ptr<IFrecencyStore> frecencyStore = nullptr,
        std::shared_ptr<IHotkeyBackend> hotkeyBackend = nullptr,
        std::shared_ptr<ConfigManager> configManager = nullptr);

    ~LauncherService();

    LauncherService(const LauncherService&) = delete;
    LauncherService& operator=(const LauncherService&) = delete;

    /// Registers an item provider (thread-safe; rejects null or duplicate providerId).
    [[nodiscard]] Result<void> registerProvider(std::shared_ptr<ILauncherProvider> provider);

    /// Sets an optional callback notified outside internal locks whenever an index refresh finishes.
    void setOnIndexUpdated(IndexUpdatedCallback callback);

    /// Loads persisted frecency scores from SQLite into the in-memory search cache.
    [[nodiscard]] Result<void> loadFrecency();

    /// Triggers a non-blocking asynchronous background index refresh.
    /// Returns `ErrorCode::AlreadyRunning` if an index refresh is already active.
    [[nodiscard]] Result<void> startAsyncRefresh();

    /// Performs synchronous index refresh (for worker threads and deterministic tests).
    /// Honors `stopToken` and rejects concurrent runs with `ErrorCode::AlreadyRunning`.
    [[nodiscard]] Result<LauncherIndexStats> refreshSync(std::stop_token stopToken = {});

    /// Cancels any active asynchronous refresh and waits for clean shutdown.
    void shutdown();

    /// High-speed non-blocking search over the current immutable snapshot + in-memory frecency.
    [[nodiscard]] std::vector<RankedLauncherItem> search(
        std::string_view query,
        size_t maxResults = 20u) const;

    /// Executes an indexed item strictly via its owning ILauncherProvider and updates frecency.
    [[nodiscard]] Result<void> executeItem(
        std::string_view itemId,
        bool runElevated = false);

    /// Hotkey management (default: "Ctrl+Shift+Space", in-window: "Ctrl+K").
    [[nodiscard]] Result<void> bindGlobalHotkey(
        std::string_view hotkeySpec,
        HotkeyTriggeredCallback onTriggered);
    void unbindGlobalHotkey();
    [[nodiscard]] bool isGlobalHotkeyBound() const;
    [[nodiscard]] std::string activeGlobalHotkey() const;
    [[nodiscard]] static constexpr std::string_view inWindowShortcut() noexcept {
        return HotkeyManager::inWindowShortcut();
    }

    [[nodiscard]] bool isIndexing() const noexcept {
        return indexing_.load(std::memory_order_acquire);
    }
    [[nodiscard]] LauncherIndexStats indexStats() const;
    [[nodiscard]] size_t indexedItemCount() const;

private:
    Result<LauncherIndexStats> rebuildIndexUnlocked(std::stop_token stopToken);

    std::shared_ptr<IFrecencyStore> frecencyStore_;
    std::unique_ptr<HotkeyManager> hotkeyManager_;
    std::shared_ptr<ConfigManager> configManager_;

    mutable std::mutex providersMutex_;
    std::vector<std::shared_ptr<ILauncherProvider>> providers_;
    std::unordered_map<std::string, std::shared_ptr<ILauncherProvider>> providerById_;

    mutable std::mutex snapshotMutex_;
    std::shared_ptr<const LauncherIndexSnapshot> snapshot_;

    mutable std::mutex frecencyMutex_;
    std::unordered_map<std::string, double> frecencyById_;

    mutable std::mutex callbackMutex_;
    IndexUpdatedCallback onIndexUpdated_;

    std::atomic<bool> indexing_{false};
    std::atomic<bool> shuttingDown_{false};
    std::jthread indexWorker_;
};

} // namespace lcc::launcher
