#include "SteamLibraryParser.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_map>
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
    std::error_code ec;
    const auto normalized = p.lexically_normal();
    std::string utf8 = pathToUtf8(normalized);
    for (char& ch : utf8) {
        if (ch == '/') {
            ch = '\\';
        } else {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
    }
    while (utf8.size() > 3u && utf8.back() == '\\') {
        utf8.pop_back();
    }
    return utf8;
}

std::string unescapeVdfString(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            const char next = raw[i + 1];
            if (next == '\\' || next == '"') {
                out.push_back(next);
                ++i;
                continue;
            }
            if (next == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (next == 't') {
                out.push_back('\t');
                ++i;
                continue;
            }
        }
        out.push_back(raw[i]);
    }
    return out;
}

bool isAllDigits(std::string_view sv) noexcept {
    if (sv.empty()) {
        return false;
    }
    for (char c : sv) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

struct VdfNode {
    std::unordered_map<std::string, std::string> values; // lowercase key -> value
    std::vector<std::pair<std::string, VdfNode>> children; // original-case key -> child
};

class VdfTokenizer {
public:
    explicit VdfTokenizer(std::string_view input) : input_(input) {}

    enum class TokenType { End, OpenBrace, CloseBrace, String, Error };

    struct Token {
        TokenType type{TokenType::End};
        std::string text;
    };

    Token next() {
        skipWhitespaceAndComments();
        if (pos_ >= input_.size()) {
            return {TokenType::End, {}};
        }

        const char c = input_[pos_];
        if (c == '{') {
            ++pos_;
            return {TokenType::OpenBrace, "{"};
        }
        if (c == '}') {
            ++pos_;
            return {TokenType::CloseBrace, "}"};
        }
        if (c == '"') {
            return readQuotedString();
        }
        return readBareToken();
    }

private:
    void skipWhitespaceAndComments() {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
                continue;
            }
            if (c == '/' && pos_ + 1 < input_.size() && input_[pos_ + 1] == '/') {
                pos_ += 2;
                while (pos_ < input_.size() && input_[pos_] != '\n') {
                    ++pos_;
                }
                continue;
            }
            break;
        }
    }

    Token readQuotedString() {
        ++pos_; // skip opening '"'
        std::string raw;
        while (pos_ < input_.size()) {
            const char c = input_[pos_++];
            if (c == '\\' && pos_ < input_.size()) {
                raw.push_back(c);
                raw.push_back(input_[pos_++]);
                continue;
            }
            if (c == '"') {
                return {TokenType::String, unescapeVdfString(raw)};
            }
            raw.push_back(c);
        }
        return {TokenType::Error, "Unterminated quoted string in VDF"};
    }

    Token readBareToken() {
        const size_t start = pos_;
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '{' || c == '}' || c == '"') {
                break;
            }
            ++pos_;
        }
        return {TokenType::String, std::string(input_.substr(start, pos_ - start))};
    }

    std::string_view input_;
    size_t pos_{0};
};

Result<VdfNode> parseVdfObject(VdfTokenizer& tok, bool expectClosingBrace, int depth) {
    if (depth > 32) {
        return Result<VdfNode>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Steam VDF nesting depth exceeded safety limit.",
            .win32Error = 0,
            .context = "SteamLibraryParser::parseVdfObject",
        });
    }

    VdfNode node;
    while (true) {
        auto keyTok = tok.next();
        if (keyTok.type == VdfTokenizer::TokenType::Error) {
            return Result<VdfNode>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = keyTok.text,
                .win32Error = 0,
                .context = "SteamLibraryParser::parseVdfObject",
            });
        }
        if (keyTok.type == VdfTokenizer::TokenType::End) {
            if (expectClosingBrace) {
                return Result<VdfNode>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Unexpected end of Steam VDF before closing brace.",
                    .win32Error = 0,
                    .context = "SteamLibraryParser::parseVdfObject",
                });
            }
            break;
        }
        if (keyTok.type == VdfTokenizer::TokenType::CloseBrace) {
            if (!expectClosingBrace) {
                return Result<VdfNode>::err(Error{
                    .code = ErrorCode::InvalidArgument,
                    .message = "Unexpected closing brace in Steam VDF root.",
                    .win32Error = 0,
                    .context = "SteamLibraryParser::parseVdfObject",
                });
            }
            break;
        }
        if (keyTok.type != VdfTokenizer::TokenType::String) {
            return Result<VdfNode>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Expected key string in Steam VDF.",
                .win32Error = 0,
                .context = "SteamLibraryParser::parseVdfObject",
            });
        }

        auto valTok = tok.next();
        if (valTok.type == VdfTokenizer::TokenType::Error) {
            return Result<VdfNode>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = valTok.text,
                .win32Error = 0,
                .context = "SteamLibraryParser::parseVdfObject",
            });
        }
        if (valTok.type == VdfTokenizer::TokenType::OpenBrace) {
            auto childRes = parseVdfObject(tok, true, depth + 1);
            if (!childRes) {
                return Result<VdfNode>::err(std::move(childRes).error());
            }
            node.children.emplace_back(std::move(keyTok.text), std::move(childRes).value());
        } else if (valTok.type == VdfTokenizer::TokenType::String) {
            node.values[toLowerAscii(keyTok.text)] = std::move(valTok.text);
        } else {
            return Result<VdfNode>::err(Error{
                .code = ErrorCode::InvalidArgument,
                .message = "Expected string or object block for Steam VDF key.",
                .win32Error = 0,
                .context = "SteamLibraryParser::parseVdfObject",
            });
        }
    }

    return Result<VdfNode>::ok(std::move(node));
}

Result<std::string> readTextFileUtf8(const std::filesystem::path& filePath) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Result<std::string>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Unable to open file: " + pathToUtf8(filePath),
            .win32Error = 0,
            .context = "SteamLibraryParser::readTextFileUtf8",
        });
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();
    // Strip optional UTF-8 BOM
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

bool SteamLibraryParser::isExcludedHelperExecutable(std::string_view filenameUtf8) noexcept {
    const std::string low = toLowerAscii(filenameUtf8);
    if (low.size() < 4u || low.substr(low.size() - 4u) != ".exe") {
        return true;
    }

    static constexpr std::array<std::string_view, 22> kExcludedSubstrings = {
        "unins",
        "uninstall",
        "vcredist",
        "vc_redist",
        "dxsetup",
        "directx",
        "dotnet",
        "ndp4",
        "ueprereq",
        "ue4prereq",
        "ue5prereq",
        "crashreport",
        "crashhandler",
        "bugreport",
        "easyanticheat_setup",
        "easyanticheat_eos_setup",
        "battleye_install",
        "install_battleye",
        "pbsvc",
        "physx",
        "openal",
        "redist",
    };

    for (std::string_view token : kExcludedSubstrings) {
        if (low.find(token) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> SteamLibraryParser::discoverCandidateExecutables(
    const std::filesystem::path& installDir) {
    std::vector<std::string> results;
    std::error_code ec;
    if (installDir.empty() || !std::filesystem::exists(installDir, ec) ||
        !std::filesystem::is_directory(installDir, ec)) {
        return results;
    }

    std::unordered_set<std::string> seen;
    constexpr int kMaxDepth = 2;
    constexpr size_t kMaxExecutables = 16u;

    auto scanDir = [&](auto&& self, const std::filesystem::path& dir, int depth) -> void {
        if (depth > kMaxDepth || results.size() >= kMaxExecutables) {
            return;
        }
        std::error_code iterEc;
        std::filesystem::directory_iterator it(
            dir, std::filesystem::directory_options::skip_permission_denied, iterEc);
        if (iterEc) {
            return;
        }

        std::vector<std::filesystem::path> subdirs;
        for (const auto& entry : it) {
            if (results.size() >= kMaxExecutables) {
                break;
            }
            std::error_code typeEc;
            if (entry.is_symlink(typeEc)) {
                continue; // Do not traverse symlinks/junctions
            }
            if (entry.is_regular_file(typeEc)) {
                const std::string ext = toLowerAscii(pathToUtf8(entry.path().extension()));
                if (ext == ".exe") {
                    const std::string fname = pathToUtf8(entry.path().filename());
                    if (!isExcludedHelperExecutable(fname)) {
                        const std::string key = normalizePathKey(entry.path());
                        if (seen.insert(key).second) {
                            results.push_back(pathToUtf8(entry.path().lexically_normal()));
                        }
                    }
                }
            } else if (entry.is_directory(typeEc) && depth < kMaxDepth) {
                const std::string dirLow = toLowerAscii(pathToUtf8(entry.path().filename()));
                if (dirLow != "_commonredist" && dirLow != "redist" && dirLow != "directx" &&
                    dirLow != "vcredist" && dirLow != "easyanticheat" && dirLow != "battleye" &&
                    dirLow != "crashreporter") {
                    subdirs.push_back(entry.path());
                }
            }
        }

        std::sort(subdirs.begin(), subdirs.end());
        for (const auto& sub : subdirs) {
            self(self, sub, depth + 1);
            if (results.size() >= kMaxExecutables) {
                break;
            }
        }
    };

    scanDir(scanDir, installDir, 0);
    std::sort(results.begin(), results.end());
    return results;
}

Result<std::vector<std::filesystem::path>> SteamLibraryParser::parseLibraryFoldersVdf(
    std::string_view vdfContent) {
    VdfTokenizer tok(vdfContent);
    auto rootRes = parseVdfObject(tok, false, 0);
    if (!rootRes) {
        return Result<std::vector<std::filesystem::path>>::err(std::move(rootRes).error());
    }

    const VdfNode* libNode = nullptr;
    for (const auto& [name, child] : rootRes.value().children) {
        const std::string low = toLowerAscii(name);
        if (low == "libraryfolders" || low == "library_folders") {
            libNode = &child;
            break;
        }
    }
    if (!libNode) {
        return Result<std::vector<std::filesystem::path>>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Missing 'libraryfolders' root block in Steam VDF.",
            .win32Error = 0,
            .context = "SteamLibraryParser::parseLibraryFoldersVdf",
        });
    }

    std::vector<std::filesystem::path> folders;
    std::unordered_set<std::string> seen;

    auto addFolder = [&](std::string_view rawPath) {
        if (rawPath.empty()) {
            return;
        }
        std::filesystem::path p = utf8ToPath(rawPath).lexically_normal();
        const std::string key = normalizePathKey(p);
        if (!key.empty() && seen.insert(key).second) {
            folders.push_back(std::move(p));
        }
    };

    // Modern format: "0" { "path" "C:\\Program Files (x86)\\Steam" ... }
    for (const auto& [key, child] : libNode->children) {
        if (!isAllDigits(key)) {
            continue;
        }
        if (auto it = child.values.find("path"); it != child.values.end()) {
            addFolder(it->second);
        }
    }

    // Legacy format: "1" "D:\\SteamLibrary"
    for (const auto& [key, val] : libNode->values) {
        if (isAllDigits(key)) {
            addFolder(val);
        }
    }

    return Result<std::vector<std::filesystem::path>>::ok(std::move(folders));
}

Result<GameEntry> SteamLibraryParser::parseAppManifestAcf(
    std::string_view acfContent,
    const std::filesystem::path& libraryRoot,
    bool scanExecutables) {
    VdfTokenizer tok(acfContent);
    auto rootRes = parseVdfObject(tok, false, 0);
    if (!rootRes) {
        return Result<GameEntry>::err(std::move(rootRes).error());
    }

    const VdfNode* appNode = nullptr;
    for (const auto& [name, child] : rootRes.value().children) {
        if (toLowerAscii(name) == "appstate") {
            appNode = &child;
            break;
        }
    }
    if (!appNode) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Missing 'AppState' block in Steam appmanifest.",
            .win32Error = 0,
            .context = "SteamLibraryParser::parseAppManifestAcf",
        });
    }

    const auto appIdIt = appNode->values.find("appid");
    const auto nameIt = appNode->values.find("name");
    const auto installDirIt = appNode->values.find("installdir");
    if (appIdIt == appNode->values.end() || appIdIt->second.empty() ||
        nameIt == appNode->values.end() || nameIt->second.empty() ||
        installDirIt == appNode->values.end() || installDirIt->second.empty()) {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Steam appmanifest is missing required fields (appid, name, installdir).",
            .win32Error = 0,
            .context = "SteamLibraryParser::parseAppManifestAcf",
        });
    }

    // Ignore Steamworks Common Redistributables (appid 228980)
    if (appIdIt->second == "228980") {
        return Result<GameEntry>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Skipped Steamworks Common Redistributables manifest.",
            .win32Error = 0,
            .context = "SteamLibraryParser::parseAppManifestAcf",
        });
    }

    const std::filesystem::path fullInstallDir =
        (libraryRoot / "steamapps" / "common" / utf8ToPath(installDirIt->second)).lexically_normal();

    GameEntry entry;
    entry.id = "steam:" + appIdIt->second;
    entry.title = nameIt->second;
    entry.source = GameSource::Steam;
    entry.installDir = pathToUtf8(fullInstallDir);
    if (scanExecutables) {
        entry.executablePaths = discoverCandidateExecutables(fullInstallDir);
    }

    return Result<GameEntry>::ok(std::move(entry));
}

Result<std::vector<GameEntry>> SteamLibraryParser::discoverGames(
    const std::vector<std::filesystem::path>& steamRoots) {
    std::vector<std::filesystem::path> libraryRoots;
    std::unordered_set<std::string> seenLibraries;

    auto addLibraryRoot = [&](const std::filesystem::path& libPath) {
        if (libPath.empty()) {
            return;
        }
        const std::string key = normalizePathKey(libPath);
        if (!key.empty() && seenLibraries.insert(key).second) {
            libraryRoots.push_back(libPath.lexically_normal());
        }
    };

    for (const auto& root : steamRoots) {
        std::error_code ec;
        if (root.empty() || !std::filesystem::exists(root, ec)) {
            continue;
        }
        addLibraryRoot(root);

        const auto vdfPath = root / "steamapps" / "libraryfolders.vdf";
        if (std::filesystem::is_regular_file(vdfPath, ec)) {
            auto textRes = readTextFileUtf8(vdfPath);
            if (textRes) {
                auto parsedRes = parseLibraryFoldersVdf(textRes.value());
                if (parsedRes) {
                    for (const auto& extraLib : parsedRes.value()) {
                        addLibraryRoot(extraLib);
                    }
                }
            }
        }
    }

    std::vector<GameEntry> games;
    std::unordered_set<std::string> seenGameIds;

    for (const auto& libRoot : libraryRoots) {
        const auto steamappsDir = libRoot / "steamapps";
        std::error_code ec;
        if (!std::filesystem::is_directory(steamappsDir, ec)) {
            continue;
        }

        std::filesystem::directory_iterator it(
            steamappsDir, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) {
            continue;
        }

        for (const auto& entry : it) {
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc)) {
                continue;
            }
            const std::string filename = toLowerAscii(pathToUtf8(entry.path().filename()));
            if (filename.rfind("appmanifest_", 0) != 0 ||
                filename.size() < 4u ||
                filename.substr(filename.size() - 4u) != ".acf") {
                continue;
            }

            auto acfTextRes = readTextFileUtf8(entry.path());
            if (!acfTextRes) {
                continue;
            }
            auto gameRes = parseAppManifestAcf(acfTextRes.value(), libRoot, true);
            if (!gameRes) {
                continue;
            }
            if (seenGameIds.insert(gameRes.value().id).second) {
                games.push_back(std::move(gameRes).value());
            }
        }
    }

    std::sort(games.begin(), games.end(), [](const GameEntry& a, const GameEntry& b) {
        return toLowerAscii(a.title) < toLowerAscii(b.title);
    });

    return Result<std::vector<GameEntry>>::ok(std::move(games));
}

std::vector<std::filesystem::path> SteamLibraryParser::defaultSteamRoots() {
    std::vector<std::filesystem::path> roots;
    if (auto pf86 = readEnvPath("ProgramFiles(x86)")) {
        roots.push_back(*pf86 / "Steam");
    }
    if (auto pf = readEnvPath("ProgramFiles")) {
        roots.push_back(*pf / "Steam");
    }
    if (roots.empty()) {
        roots.emplace_back(R"(C:\Program Files (x86)\Steam)");
    }
    return roots;
}

} // namespace lcc::gaming
