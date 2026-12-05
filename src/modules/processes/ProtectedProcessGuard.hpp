#pragma once

#include "lcc/contracts/ProcessTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_set>

namespace lcc::processes {

/// Guards critical Windows system processes, self processes, and PID reuse races
/// on both UI and elevated Helper sides (SECURITY.md §5).
class ProtectedProcessGuard final {
public:
    explicit ProtectedProcessGuard(uint32_t selfPid = 0);

    /// Loads additional protected rules from a curated JSON file (keeps built-in
    /// critical defaults even if file is missing or malformed).
    Result<void> loadRulesFromFile(const std::filesystem::path& path);
    Result<void> loadRulesFromJson(std::string_view jsonText);

    [[nodiscard]] bool isProtected(const ProcessInfo& info) const noexcept;
    [[nodiscard]] bool isProtectedByIdentity(
        uint32_t pid,
        std::string_view imageName,
        bool isOsCritical) const noexcept;

    /// Verifies both critical-process protection and (PID + CreationTime) match.
    [[nodiscard]] Result<void> validateMutationTarget(
        const ProcessInfo& liveTarget,
        uint32_t expectedPid,
        uint64_t expectedCreationTimeFileTime) const;

    [[nodiscard]] static std::string normalizeImageName(std::string_view name);

private:
    void seedBuiltInDefaults();

    uint32_t selfPid_{0};
    std::unordered_set<uint32_t> protectedPids_;
    std::unordered_set<std::string> protectedNames_;
};

} // namespace lcc::processes
