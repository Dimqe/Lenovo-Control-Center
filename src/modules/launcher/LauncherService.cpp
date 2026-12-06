#include "LauncherService.hpp"

#include <chrono>
#include <unordered_set>
#include <utility>

namespace lcc::launcher {

namespace {

std::string buildDedupeKey(const LauncherItem& item) {
    std::string target = toLowerAscii(item.executableOrUri);
    // Normalize trailing slashes for deduplication
    while (target.size() > 3u && (target.back() == '\\' || target.back() == '/')) {
        target.pop_back();
    }
    return std::to_string(static_cast<int>(item.kind)) + "|" + target + "|" + toLowerAscii(item.arguments);
}

int64_t currentUtcMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

LauncherService::LauncherService(
    std::shared_ptr<IFrecencyStore> frecencyStore,
    std::shared_ptr<IHotkeyBackend> hotkeyBackend,
    std::shared_ptr<ConfigManager> configManager)
    : frecencyStore_(std::move(frecencyStore))
    , hotkeyManager_(hotkeyBackend ? std::make_unique<HotkeyManager>(std::move(hotkeyBackend)) : nullptr)
    , configManager_(std::move(configManager))
    , snapshot_(std::make_shared<LauncherIndexSnapshot>()) {}

LauncherService::~LauncherService() {
    shutdown();
}

Result<void> LauncherService::registerProvider(std::shared_ptr<ILauncherProvider> provider) {
    if (!provider) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Launcher provider cannot be null.",
            .win32Error = 0,
            .context = "LauncherService::registerProvider",
        });
    }
    const std::string id = provider->providerId();
    if (id.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Launcher provider ID cannot be empty.",
            .win32Error = 0,
            .context = "LauncherService::registerProvider",
        });
    }

    std::lock_guard<std::mutex> lock(providersMutex_);
    if (providerById_.contains(id)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Duplicate launcher provider registration: " + id,
            .win32Error = 0,
            .context = "LauncherService::registerProvider",
        });
    }
    providerById_.emplace(id, provider);
    providers_.push_back(std::move(provider));
    return Result<void>::ok();
}

void LauncherService::setOnIndexUpdated(IndexUpdatedCallback callback) {
    std::lock_guard<std::mutex> lock(callbackMutex_);
    onIndexUpdated_ = std::move(callback);
}

Result<void> LauncherService::loadFrecency() {
    if (!frecencyStore_) {
        return Result<void>::ok();
    }
    auto res = frecencyStore_->loadAll();
    if (!res) {
        return Result<void>::err(res.error());
    }

    std::unordered_map<std::string, double> nextMap;
    nextMap.reserve(res.value().size());
    for (const auto& [id, rec] : res.value()) {
        nextMap.emplace(id, rec.frecencyScore);
    }

    std::lock_guard<std::mutex> lock(frecencyMutex_);
    frecencyById_ = std::move(nextMap);
    return Result<void>::ok();
}

Result<void> LauncherService::startAsyncRefresh() {
    if (shuttingDown_.load(std::memory_order_acquire)) {
        return Result<void>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "LauncherService is shutting down.",
            .win32Error = 0,
            .context = "LauncherService::startAsyncRefresh",
        });
    }

    bool expected = false;
    if (!indexing_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return Result<void>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "Launcher index refresh is already in progress.",
            .win32Error = 0,
            .context = "LauncherService::startAsyncRefresh",
        });
    }

    if (indexWorker_.joinable()) {
        indexWorker_.join();
    }

    indexWorker_ = std::jthread([this](std::stop_token stopToken) {
        struct Guard {
            std::atomic<bool>& flag;
            ~Guard() { flag.store(false, std::memory_order_release); }
        } guard{indexing_};

        auto res = rebuildIndexUnlocked(stopToken);
        if (res && !stopToken.stop_requested()) {
            IndexUpdatedCallback cb;
            {
                std::lock_guard<std::mutex> lock(callbackMutex_);
                cb = onIndexUpdated_;
            }
            if (cb) {
                cb(res.value());
            }
        }
    });

    return Result<void>::ok();
}

Result<LauncherIndexStats> LauncherService::refreshSync(std::stop_token stopToken) {
    if (shuttingDown_.load(std::memory_order_acquire)) {
        return Result<LauncherIndexStats>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "LauncherService is shutting down.",
            .win32Error = 0,
            .context = "LauncherService::refreshSync",
        });
    }

    bool expected = false;
    if (!indexing_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return Result<LauncherIndexStats>::err(Error{
            .code = ErrorCode::AlreadyRunning,
            .message = "Launcher index refresh is already in progress.",
            .win32Error = 0,
            .context = "LauncherService::refreshSync",
        });
    }

    struct Guard {
        std::atomic<bool>& flag;
        ~Guard() { flag.store(false, std::memory_order_release); }
    } guard{indexing_};

    auto res = rebuildIndexUnlocked(stopToken);
    if (res && !stopToken.stop_requested()) {
        IndexUpdatedCallback cb;
        {
            std::lock_guard<std::mutex> lock(callbackMutex_);
            cb = onIndexUpdated_;
        }
        if (cb) {
            cb(res.value());
        }
    }
    return res;
}

Result<LauncherIndexStats> LauncherService::rebuildIndexUnlocked(std::stop_token stopToken) {
    const auto startTime = std::chrono::steady_clock::now();

    std::vector<std::shared_ptr<ILauncherProvider>> providersSnapshot;
    {
        std::lock_guard<std::mutex> lock(providersMutex_);
        providersSnapshot = providers_;
    }

    auto nextSnap = std::make_shared<LauncherIndexSnapshot>();
    nextSnap->stats.providerCount = providersSnapshot.size();

    std::unordered_set<std::string> seenDedupeKeys;
    std::unordered_set<std::string> seenIds;

    for (const auto& provider : providersSnapshot) {
        if (stopToken.stop_requested()) {
            return Result<LauncherIndexStats>::err(Error{
                .code = ErrorCode::Cancelled,
                .message = "Launcher index refresh was cancelled.",
                .win32Error = 0,
                .context = "LauncherService::rebuildIndexUnlocked",
            });
        }

        const std::string provId = provider->providerId();
        auto itemsRes = provider->collectItems(stopToken);
        if (!itemsRes) {
            if (itemsRes.error().code == ErrorCode::Cancelled || stopToken.stop_requested()) {
                return Result<LauncherIndexStats>::err(Error{
                    .code = ErrorCode::Cancelled,
                    .message = "Launcher index refresh was cancelled.",
                    .win32Error = 0,
                    .context = "LauncherService::rebuildIndexUnlocked",
                });
            }
            ++nextSnap->stats.providerErrors;
            continue;
        }

        for (auto& item : itemsRes.value()) {
            if (stopToken.stop_requested()) {
                return Result<LauncherIndexStats>::err(Error{
                    .code = ErrorCode::Cancelled,
                    .message = "Launcher index refresh was cancelled.",
                    .win32Error = 0,
                    .context = "LauncherService::rebuildIndexUnlocked",
                });
            }
            if (item.id.empty() || item.title.empty()) {
                continue;
            }
            const std::string dedupeKey = buildDedupeKey(item);
            if (!seenIds.insert(item.id).second || !seenDedupeKeys.insert(dedupeKey).second) {
                ++nextSnap->stats.duplicatesRemoved;
                continue;
            }

            const size_t idx = nextSnap->items.size();
            nextSnap->idToIndex.emplace(item.id, idx);
            nextSnap->idToProviderId.emplace(item.id, provId);
            nextSnap->items.push_back(preprocessLauncherItem(std::move(item)));
        }
    }

    const auto elapsedMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTime).count());

    nextSnap->stats.totalItems = nextSnap->items.size();
    nextSnap->stats.lastRefreshDurationMs = elapsedMs;

    const LauncherIndexStats finalStats = nextSnap->stats;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        snapshot_ = std::move(nextSnap);
    }

    return Result<LauncherIndexStats>::ok(finalStats);
}

void LauncherService::shutdown() {
    shuttingDown_.store(true, std::memory_order_release);
    if (indexWorker_.joinable()) {
        indexWorker_.request_stop();
        indexWorker_.join();
    }
    if (hotkeyManager_) {
        hotkeyManager_->unbindGlobalHotkey();
    }
}

std::vector<RankedLauncherItem> LauncherService::search(
    std::string_view query,
    size_t maxResults) const {
    std::shared_ptr<const LauncherIndexSnapshot> snap;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        snap = snapshot_;
    }
    if (!snap || snap->items.empty()) {
        return {};
    }

    std::unordered_map<std::string, double> frecencyCopy;
    {
        std::lock_guard<std::mutex> lock(frecencyMutex_);
        frecencyCopy = frecencyById_;
    }

    return FuzzyFrecencyRanker::rank(snap->items, query, frecencyCopy, maxResults);
}

Result<void> LauncherService::executeItem(std::string_view itemId, bool runElevated) {
    if (itemId.empty()) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Launcher item ID must not be empty.",
            .win32Error = 0,
            .context = "LauncherService::executeItem",
        });
    }

    LauncherItem targetItem;
    std::string providerId;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        if (!snapshot_) {
            return Result<void>::err(Error{
                .code = ErrorCode::NotFound,
                .message = "Launcher index is empty.",
                .win32Error = 0,
                .context = "LauncherService::executeItem",
            });
        }
        const std::string key(itemId);
        auto idxIt = snapshot_->idToIndex.find(key);
        auto provIt = snapshot_->idToProviderId.find(key);
        if (idxIt == snapshot_->idToIndex.end() || provIt == snapshot_->idToProviderId.end()) {
            return Result<void>::err(Error{
                .code = ErrorCode::NotFound,
                .message = "Requested launcher item was not found in the index.",
                .win32Error = 0,
                .context = "LauncherService::executeItem",
            });
        }
        targetItem = snapshot_->items[idxIt->second].item;
        providerId = provIt->second;
    }

    std::shared_ptr<ILauncherProvider> provider;
    {
        std::lock_guard<std::mutex> lock(providersMutex_);
        if (auto it = providerById_.find(providerId); it != providerById_.end()) {
            provider = it->second;
        }
    }
    if (!provider) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Owning launcher provider is no longer registered.",
            .win32Error = 0,
            .context = "LauncherService::executeItem",
        });
    }

    // Execute strictly outside all internal locks.
    auto execRes = provider->executeItem(targetItem, runElevated);
    if (!execRes) {
        return execRes;
    }

    const int64_t nowMs = currentUtcMs();
    double updatedScore = computeFrecencyScore(1, nowMs, nowMs);
    if (frecencyStore_) {
        if (auto recRes = frecencyStore_->recordLaunch(targetItem.id, nowMs); recRes) {
            updatedScore = recRes.value().frecencyScore;
        }
    }
    {
        std::lock_guard<std::mutex> lock(frecencyMutex_);
        frecencyById_[targetItem.id] = updatedScore;
    }

    return Result<void>::ok();
}

Result<void> LauncherService::bindGlobalHotkey(
    std::string_view hotkeySpec,
    HotkeyTriggeredCallback onTriggered) {
    if (!hotkeyManager_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Hotkey backend is not configured on LauncherService.",
            .win32Error = 0,
            .context = "LauncherService::bindGlobalHotkey",
        });
    }
    auto res = hotkeyManager_->bindGlobalHotkey(hotkeySpec, std::move(onTriggered));
    if (res && configManager_) {
        AppConfig cfg = configManager_->config();
        cfg.launcherHotkey = hotkeyManager_->activeGlobalHotkey();
        configManager_->setConfig(std::move(cfg));
        (void)configManager_->save();
    }
    return res;
}

void LauncherService::unbindGlobalHotkey() {
    if (hotkeyManager_) {
        hotkeyManager_->unbindGlobalHotkey();
    }
}

bool LauncherService::isGlobalHotkeyBound() const {
    return hotkeyManager_ && hotkeyManager_->isGlobalHotkeyBound();
}

std::string LauncherService::activeGlobalHotkey() const {
    return hotkeyManager_ ? hotkeyManager_->activeGlobalHotkey() : std::string{};
}

LauncherIndexStats LauncherService::indexStats() const {
    std::lock_guard<std::mutex> lock(snapshotMutex_);
    return snapshot_ ? snapshot_->stats : LauncherIndexStats{};
}

size_t LauncherService::indexedItemCount() const {
    std::lock_guard<std::mutex> lock(snapshotMutex_);
    return snapshot_ ? snapshot_->items.size() : 0u;
}

} // namespace lcc::launcher
