#pragma once

#include "lcc/contracts/GamingTypes.hpp"
#include "lcc/contracts/Result.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::gaming {

/// Pure Layer 3 parser for Steam `libraryfolders.vdf` and `appmanifest_*.acf` files.
/// All returned paths and titles in GameEntry are UTF-8 encoded.
/// Performs blocking filesystem I/O and MUST NOT be called on the UI thread.
class SteamLibraryParser final {
public:
    /// Parses a Valve KeyValues (VDF/ACF) `libraryfolders.vdf` document and extracts
    /// all configured Steam library root paths (supports both legacy numbered string
    /// values and modern object entries with a `"path"` key).
    [[nodiscard]] static Result<std::vector<std::filesystem::path>> parseLibraryFoldersVdf(
        std::string_view vdfContent);

    /// Parses a single `appmanifest_<appid>.acf` file content and builds a GameEntry.
    /// `libraryRoot` is the parent Steam library directory containing `steamapps/`.
    /// If `scanExecutables` is true, discovers candidate game `.exe` binaries under
    /// `<libraryRoot>/steamapps/common/<installdir>` (excluding known redistributables
    /// and uninstallers).
    [[nodiscard]] static Result<GameEntry> parseAppManifestAcf(
        std::string_view acfContent,
        const std::filesystem::path& libraryRoot,
        bool scanExecutables = true);

    /// Discovers installed Steam games across the provided `steamRoots` (each expected
    /// to contain `steamapps/libraryfolders.vdf` and/or `steamapps/appmanifest_*.acf`).
    /// Deduplicates library roots and Steam app IDs cleanly.
    [[nodiscard]] static Result<std::vector<GameEntry>> discoverGames(
        const std::vector<std::filesystem::path>& steamRoots);

    /// Returns standard Windows default Steam install root candidates without
    /// requiring `<windows.h>` (uses environment variables + conventional paths).
    [[nodiscard]] static std::vector<std::filesystem::path> defaultSteamRoots();

    /// Scans `installDir` (bounded depth <= 2) for likely game `.exe` files,
    /// filtering out uninstallers, crash reporters, and redistributable installers.
    [[nodiscard]] static std::vector<std::string> discoverCandidateExecutables(
        const std::filesystem::path& installDir);

    /// Returns true if an `.exe` filename is a known non-game utility (uninstaller,
    /// redistributable, crash reporter, updater, etc.).
    [[nodiscard]] static bool isExcludedHelperExecutable(std::string_view filenameUtf8) noexcept;
};

} // namespace lcc::gaming
