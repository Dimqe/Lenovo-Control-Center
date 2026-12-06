#pragma once

#include "lcc/contracts/LauncherTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lcc::launcher {

struct FrecencyRecord {
    std::string itemId;
    int64_t launchCount{0};
    int64_t lastLaunchedUtcMs{0};
    double frecencyScore{0.0};
};

struct PreprocessedLauncherItem {
    LauncherItem item;
    std::string titleLower;
    std::string subtitleLower;
};

struct RankedLauncherItem {
    LauncherItem item;
    double fuzzyScore{0.0};
    double frecencyBonus{0.0};
    double totalScore{0.0};
};

/// Computes deterministic frecency score from launch count and elapsed time since last launch.
/// Uses Mozilla-style exponential recency buckets (<4h, <24h, <7d, <30d, older).
[[nodiscard]] double computeFrecencyScore(
    int64_t launchCount,
    int64_t lastLaunchedUtcMs,
    int64_t nowUtcMs) noexcept;

/// Converts ASCII letters to lowercase into a pre-normalized string for zero-alloc matching.
[[nodiscard]] std::string toLowerAscii(std::string_view input);

/// Preprocesses a LauncherItem once during background indexing so searches do zero lowercasing.
[[nodiscard]] PreprocessedLauncherItem preprocessLauncherItem(LauncherItem item);

/// Pure Layer 3 high-performance Fuzzy + Frecency Ranker.
/// Designed to rank 5,000+ pre-normalized items in < 15 ms (typical < 3 ms) using stack-only
/// matching and partial_sort for top-K extraction.
class FuzzyFrecencyRanker final {
public:
    /// Computes fuzzy match score for `queryLower` against `candidateLower`.
    /// Returns negative value (-1.0) if `queryLower` is not a subsequence of `candidateLower`.
    [[nodiscard]] static double scoreFuzzyMatch(
        std::string_view queryLower,
        std::string_view candidateLower) noexcept;

    /// Ranks `items` against `rawQuery` using fuzzy matching + frecency map (`itemId -> score`).
    /// When `rawQuery` is empty, returns top items ordered by frecency (and kind/title tie-break).
    [[nodiscard]] static std::vector<RankedLauncherItem> rank(
        const std::vector<PreprocessedLauncherItem>& items,
        std::string_view rawQuery,
        const std::unordered_map<std::string, double>& frecencyById,
        size_t maxResults = 20u);
};

} // namespace lcc::launcher
