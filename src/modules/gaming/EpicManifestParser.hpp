#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <filesystem>
#include <string_view>
#include <vector>

namespace lcc::gaming {

/// Pure Layer 3 parser for Epic Games Launcher `.item` JSON manifests.
/// All returned strings and paths in GameEntry are UTF-8 encoded.
/// Performs blocking filesystem I/O and MUST NOT be called on the UI thread.
class EpicManifestParser final {
public:
    /// Parses a single Epic `.item` manifest JSON document into a GameEntry.
    /// Skips incomplete installs (`bIsIncompleteInstall == true`) and pure DLC
    /// manifests lacking a launchable executable.
    [[nodiscard]] static Result<GameEntry> parseItemManifestJson(
        std::string_view jsonContent,
        bool scanInstallDirExecutables = true);

    /// Discovers installed Epic Games titles from all `.item` files in the
    /// specified manifest directories. Deduplicates by Epic AppName ID.
    [[nodiscard]] static Result<std::vector<GameEntry>> discoverGames(
        const std::vector<std::filesystem::path>& manifestDirectories);

    /// Returns the default Windows Epic Games Launcher manifest directory
    /// (`%ProgramData%\Epic\EpicGamesLauncher\Data\Manifests`).
    [[nodiscard]] static std::vector<std::filesystem::path> defaultManifestDirectories();
};

} // namespace lcc::gaming
