#pragma once

#include "FuzzyFrecencyRanker.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

struct sqlite3;

namespace lcc::launcher {

/// Pure Layer 3 persistence contract for `launcher_frecency`.
class IFrecencyStore {
public:
    virtual ~IFrecencyStore() = default;

    [[nodiscard]] virtual Result<std::unordered_map<std::string, FrecencyRecord>> loadAll() = 0;

    [[nodiscard]] virtual Result<FrecencyRecord> recordLaunch(
        std::string_view itemId,
        int64_t launchedUtcMs) = 0;

    [[nodiscard]] virtual Result<void> pruneMissing(
        const std::unordered_map<std::string, bool>& validItemIds) = 0;
};

/// SQLite-backed `launcher_frecency` repository sharing the exact WAL schema of `lcc.db`
/// (`LCC-002`). Uses 100% parameterized prepared statements and recovers gracefully from
/// corrupt database files.
class SqliteFrecencyStore final : public IFrecencyStore {
public:
    explicit SqliteFrecencyStore(std::filesystem::path dbPath);
    ~SqliteFrecencyStore() override;

    SqliteFrecencyStore(const SqliteFrecencyStore&) = delete;
    SqliteFrecencyStore& operator=(const SqliteFrecencyStore&) = delete;

    [[nodiscard]] Result<void> open();
    void close() noexcept;

    [[nodiscard]] Result<std::unordered_map<std::string, FrecencyRecord>> loadAll() override;
    [[nodiscard]] Result<FrecencyRecord> recordLaunch(
        std::string_view itemId,
        int64_t launchedUtcMs) override;
    [[nodiscard]] Result<void> pruneMissing(
        const std::unordered_map<std::string, bool>& validItemIds) override;

private:
    Result<void> openUnlocked();
    void closeUnlocked() noexcept;

    std::filesystem::path dbPath_;
    mutable std::mutex mutex_;
    ::sqlite3* db_{nullptr};
};

} // namespace lcc::launcher
