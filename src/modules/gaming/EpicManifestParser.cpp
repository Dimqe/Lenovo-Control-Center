#include "EpicManifestParser.hpp"

#include "SteamLibraryParser.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace lcc::gaming {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path utf8ToPath(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string normalizePathKey(const std::filesystem::path& p) {
    std::string utf8 = pathToUtf8(p.lexically_normal());
    for (char& ch : utf8) {
        if (ch == '/') {
            ch = '\\';
        } else {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
    }
    return utf8;
}

Result<std::string> readTextFileUtf8(const std::filesystem::path& filePath) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Unable to open Epic manifest: " + pathToUtf8(filePath),
            .win32Error = 0,
            .context = "EpicManifestParser::readTextFileUtf8",
        });
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();
    if (content.size() >= 3u &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }
    return Result<std::string>::ok(std::move(content));
}

std::optional<std::filesystem::path> readEnvPath(const char* name) {
#if defined(_MSC_VER)
    char* raw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&raw, &len, name) == 0 && raw != nullptr) {
        std::filesystem::path result = utf8ToPath(raw);
        std::free(raw);
        if (!result.empty()) {
            return result;
        }
    }
#else
    if (const char* raw = std::getenv(name); raw != nullptr && *raw != '\0') {
        return utf8ToPath(raw);
    }
#endif
    return std::nullopt;
}

} // namespace

Result<GameEntry> EpicManifestParser::parseItemManifestJson(
    std::string_view jsonContent,
    bool scanInstallDirExecutables) {
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(jsonContent);
    } catch (const std::exception& ex) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = std::string("Invalid Epic .item JSON: ") + ex.what(),
            .win32Error = 0,
            .context = "EpicManifestParser::parseItemManifestJson",
        });
    }

    if (!doc.is_object()) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Epic .item manifest root must be a JSON object.",
            .win32Error = 0,
            .context = "EpicManifestParser::parseItemManifestJson",
        });
    }

    if (doc.value("bIsIncompleteInstall", false)) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Skipped incomplete Epic Games installation.",
            .win32Error = 0,
            .context = "EpicManifestParser::parseItemManifestJson",
        });
    }

    const std::string appName = doc.value("AppName", std::string{});
    const std::string mainGameAppName = doc.value("MainGameAppName", std::string{});
    const std::string displayName = doc.value("DisplayName", std::string{});
    const std::string installLocation = doc.value("InstallLocation", std::string{});
    const std::string launchExecutable = doc.value("LaunchExecutable", std::string{});

    if (appName.empty() || displayName.empty() || installLocation.empty()) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Epic .item manifest missing AppName, DisplayName, or InstallLocation.",
            .win32Error = 0,
            .context = "EpicManifestParser::parseItemManifestJson",
        });
    }

    // Skip pure DLC / addon manifests that belong to a different main game and have no executable.
    if (!mainGameAppName.empty() && mainGameAppName != appName && launchExecutable.empty()) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Skipped Epic DLC manifest without launch executable.",
            .win32Error = 0,
            .context = "EpicManifestParser::parseItemManifestJson",
        });
    }

    const std::filesystem::path installPath = utf8ToPath(installLocation).lexically_normal();

    GameEntry entry;
    entry.id = "epic:" + appName;
    entry.title = displayName;
    entry.source = GameSource::Epic;
    entry.installDir = pathToUtf8(installPath);

    std::unordered_set<std::string> seenExe;
    auto pushExe = [&](const std::filesystem::path& exePath) {
        if (exePath.empty()) {
            return;
        }
        const auto norm = exePath.lexically_normal();
        const std::string key = normalizePathKey(norm);
        if (!key.empty() && seenExe.insert(key).second) {
            entry.executablePaths.push_back(pathToUtf8(norm));
        }
    };

    if (!launchExecutable.empty()) {
        const auto launchPath = utf8ToPath(launchExecutable);
        if (launchPath.is_absolute()) {
            pushExe(launchPath);
        } else {
            pushExe(installPath / launchPath);
        }
    }

    if (scanInstallDirExecutables) {
        const auto discovered = SteamLibraryParser::discoverCandidateExecutables(installPath);
        for (const auto& exe : discovered) {
            pushExe(utf8ToPath(exe));
        }
    }

    return Result<GameEntry>::ok(std::move(entry));
}

Result<std::vector<GameEntry>> EpicManifestParser::discoverGames(
    const std::vector<std::filesystem::path>& manifestDirectories) {
    std::vector<GameEntry> games;
    std::unordered_set<std::string> seenIds;

    for (const auto& dir : manifestDirectories) {
        std::error_code ec;
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
            continue;
        }

        std::filesystem::directory_iterator it(
            dir, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) {
            continue;
        }

        for (const auto& entry : it) {
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc)) {
                continue;
            }
            const std::string ext = toLowerAscii(pathToUtf8(entry.path().extension()));
            if (ext != ".item") {
                continue;
            }

            auto textRes = readTextFileUtf8(entry.path());
            if (!textRes) {
                continue;
            }
            auto gameRes = parseItemManifestJson(textRes.value(), true);
            if (!gameRes) {
                continue;
            }
            if (seenIds.insert(gameRes.value().id).second) {
                games.push_back(std::move(gameRes).value());
            }
        }
    }

    std::sort(games.begin(), games.end(), [](const GameEntry& a, const GameEntry& b) {
        return toLowerAscii(a.title) < toLowerAscii(b.title);
    });

    return Result<std::vector<GameEntry>>::ok(std::move(games));
}

std::vector<std::filesystem::path> EpicManifestParser::defaultManifestDirectories() {
    std::vector<std::filesystem::path> dirs;
    if (auto progData = readEnvPath("ProgramData")) {
        dirs.push_back(*progData / "Epic" / "EpicGamesLauncher" / "Data" / "Manifests");
    } else {
        dirs.emplace_back(R"(C:\ProgramData\Epic\EpicGamesLauncher\Data\Manifests)");
    }
    return dirs;
}

} // namespace lcc::gaming
