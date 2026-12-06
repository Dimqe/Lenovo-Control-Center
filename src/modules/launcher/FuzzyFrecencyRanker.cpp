#include "FuzzyFrecencyRanker.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace lcc::launcher {

namespace {

constexpr int64_t kHourMs = 3'600'000LL;
constexpr int64_t kDayMs = 24LL * kHourMs;

bool isWordBoundary(std::string_view text, size_t idx) noexcept {
    if (idx == 0u) {
        return true;
    }
    const char prev = text[idx - 1u];
    return prev == ' ' || prev == '-' || prev == '_' || prev == '.' || prev == '\\' || prev == '/';
}

double kindBasePriority(LauncherItemKind kind) noexcept {
    switch (kind) {
        case LauncherItemKind::Application: return 6.0;
        case LauncherItemKind::LccCommand: return 5.0;
        case LauncherItemKind::CustomCommand: return 4.0;
        case LauncherItemKind::File: return 2.0;
    }
    return 0.0;
}

} // namespace

double computeFrecencyScore(
    int64_t launchCount,
    int64_t lastLaunchedUtcMs,
    int64_t nowUtcMs) noexcept {
    if (launchCount <= 0) {
        return 0.0;
    }
    const int64_t ageMs = (nowUtcMs > lastLaunchedUtcMs) ? (nowUtcMs - lastLaunchedUtcMs) : 0LL;
    double recencyWeight = 10.0;
    if (ageMs < 4LL * kHourMs) {
        recencyWeight = 100.0;
    } else if (ageMs < kDayMs) {
        recencyWeight = 70.0;
    } else if (ageMs < 7LL * kDayMs) {
        recencyWeight = 45.0;
    } else if (ageMs < 30LL * kDayMs) {
        recencyWeight = 20.0;
    }
    // Logarithmic frequency damping prevents a single legacy item from dominating forever.
    const double freqFactor = 1.0 + std::log2(static_cast<double>(launchCount));
    return recencyWeight * freqFactor;
}

std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

PreprocessedLauncherItem preprocessLauncherItem(LauncherItem item) {
    PreprocessedLauncherItem out;
    out.titleLower = toLowerAscii(item.title);
    out.subtitleLower = toLowerAscii(item.subtitle);
    out.item = std::move(item);
    return out;
}

double FuzzyFrecencyRanker::scoreFuzzyMatch(
    std::string_view queryLower,
    std::string_view candidateLower) noexcept {
    if (queryLower.empty()) {
        return 0.0;
    }
    if (candidateLower.empty() || queryLower.size() > candidateLower.size()) {
        return -1.0;
    }

    // Fast path: exact match or prefix match
    if (candidateLower == queryLower) {
        return 220.0;
    }
    if (candidateLower.starts_with(queryLower)) {
        const double lengthPenalty = std::min(30.0, static_cast<double>(candidateLower.size() - queryLower.size()) * 0.5);
        return 180.0 - lengthPenalty;
    }

    // Fast contiguous substring check (common case)
    if (const size_t subPos = candidateLower.find(queryLower); subPos != std::string_view::npos) {
        double score = 135.0;
        if (isWordBoundary(candidateLower, subPos)) {
            score += 25.0;
        }
        score -= std::min(35.0, static_cast<double>(subPos) * 0.8);
        score -= std::min(20.0, static_cast<double>(candidateLower.size() - queryLower.size()) * 0.25);
        return std::max(1.0, score);
    }

    // Subsequence fuzzy scan (zero heap allocations)
    size_t qi = 0;
    size_t lastMatch = 0;
    bool hasMatch = false;
    int consecutive = 0;
    double score = 0.0;

    for (size_t ci = 0; ci < candidateLower.size() && qi < queryLower.size(); ++ci) {
        if (candidateLower[ci] == queryLower[qi]) {
            score += 12.0;
            if (isWordBoundary(candidateLower, ci)) {
                score += 14.0;
            }
            if (hasMatch && ci == lastMatch + 1u) {
                ++consecutive;
                score += 10.0 * static_cast<double>(std::min(consecutive, 5));
            } else {
                consecutive = 0;
                if (hasMatch) {
                    const size_t gap = ci - lastMatch - 1u;
                    score -= std::min(12.0, static_cast<double>(gap) * 1.2);
                } else {
                    score -= std::min(15.0, static_cast<double>(ci) * 0.6);
                }
            }
            lastMatch = ci;
            hasMatch = true;
            ++qi;
        }
    }

    if (qi < queryLower.size()) {
        return -1.0;
    }

    score -= std::min(20.0, static_cast<double>(candidateLower.size() - queryLower.size()) * 0.2);
    return std::max(1.0, score);
}

std::vector<RankedLauncherItem> FuzzyFrecencyRanker::rank(
    const std::vector<PreprocessedLauncherItem>& items,
    std::string_view rawQuery,
    const std::unordered_map<std::string, double>& frecencyById,
    size_t maxResults) {
    if (items.empty() || maxResults == 0u) {
        return {};
    }

    // Trim whitespace & lowercase query once
    while (!rawQuery.empty() && std::isspace(static_cast<unsigned char>(rawQuery.front())) != 0) {
        rawQuery.remove_prefix(1);
    }
    while (!rawQuery.empty() && std::isspace(static_cast<unsigned char>(rawQuery.back())) != 0) {
        rawQuery.remove_suffix(1);
    }
    const std::string queryLower = toLowerAscii(rawQuery);
    const bool hasQuery = !queryLower.empty();

    struct CandidateScore {
        size_t index{0};
        double fuzzy{0.0};
        double frecency{0.0};
        double total{0.0};
    };

    std::vector<CandidateScore> scored;
    scored.reserve(hasQuery ? std::min<size_t>(items.size(), 512u) : items.size());

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& entry = items[i];
        double fuzzy = 0.0;
        if (hasQuery) {
            const double titleScore = scoreFuzzyMatch(queryLower, entry.titleLower);
            double subScore = -1.0;
            if (titleScore < 180.0 && !entry.subtitleLower.empty()) {
                subScore = scoreFuzzyMatch(queryLower, entry.subtitleLower);
                if (subScore > 0.0) {
                    subScore *= 0.55; // Subtitle matches rank below title matches
                }
            }
            fuzzy = std::max(titleScore, subScore);
            if (fuzzy < 0.0) {
                continue;
            }
        }

        double frecency = entry.item.frecencyScore;
        if (const auto it = frecencyById.find(entry.item.id); it != frecencyById.end()) {
            frecency = std::max(frecency, it->second);
        }

        // Bounded frecency boost so strong recency lifts tie/close matches without overriding exact hits
        const double frecencyBonus = (frecency > 0.0) ? std::min(120.0, frecency * 0.25) : 0.0;
        const double total = fuzzy + frecencyBonus + kindBasePriority(entry.item.kind);
        scored.push_back(CandidateScore{i, fuzzy, frecencyBonus, total});
    }

    if (scored.empty()) {
        return {};
    }

    const size_t k = std::min(maxResults, scored.size());
    std::partial_sort(
        scored.begin(),
        scored.begin() + static_cast<std::ptrdiff_t>(k),
        scored.end(),
        [&](const CandidateScore& a, const CandidateScore& b) {
            if (a.total != b.total) {
                return a.total > b.total;
            }
            return items[a.index].titleLower < items[b.index].titleLower;
        });

    std::vector<RankedLauncherItem> out;
    out.reserve(k);
    for (size_t i = 0; i < k; ++i) {
        const auto& c = scored[i];
        RankedLauncherItem ranked;
        ranked.item = items[c.index].item;
        if (const auto it = frecencyById.find(ranked.item.id); it != frecencyById.end()) {
            ranked.item.frecencyScore = it->second;
        }
        ranked.fuzzyScore = c.fuzzy;
        ranked.frecencyBonus = c.frecency;
        ranked.totalScore = c.total;
        out.push_back(std::move(ranked));
    }
    return out;
}

} // namespace lcc::launcher
