#include "CustomCommandsProvider.hpp"
#include "FuzzyFrecencyRanker.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace lcc::launcher {

namespace {

using json = nlohmann::json;

bool hasControlChars(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20u || c == 0x7Fu) {
            return true;
        }
    }
    return false;
}

bool isBlockedShellBinary(std::string_view exePath) {
    const std::string lower = toLowerAscii(exePath);
    const size_t sep = lower.find_last_of("\\/");
    const std::string_view base = (sep == std::string::npos)
        ? std::string_view(lower)
        : std::string_view(lower).substr(sep + 1u);

    static constexpr std::string_view kBlocked[] = {
        "cmd.exe", "cmd",
        "powershell.exe", "powershell",
        "pwsh.exe", "pwsh",
        "wscript.exe", "cscript.exe",
        "mshta.exe", "rundll32.exe",
        "regsvr32.exe", "certutil.exe",
    };
    for (std::string_view b : kBlocked) {
        if (base == b) {
            return true;
        }
    }
    return false;
}

} // namespace

Result<void> validateCustomCommandEntry(const CustomCommandEntry& entry) {
    if (entry.id.empty() || entry.id.size() > 64u || hasControlChars(entry.id)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Custom command ID is empty or invalid.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::validate",
        });
    }
    if (entry.title.empty() || entry.title.size() > 128u || hasControlChars(entry.title)) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Custom command title is empty or invalid.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::validate",
        });
    }
    if (entry.executablePath.empty() || entry.executablePath.size() > 1024u ||
        hasControlChars(entry.executablePath) ||
        entry.executablePath.find("..") != std::string::npos) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Custom command executable path is invalid or contains traversal.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::validate",
        });
    }
    if (isBlockedShellBinary(entry.executablePath)) {
        return Result<void>::err(Error{
            .code = ErrorCode::ProtectedTarget,
            .message = "Arbitrary shell interpreters are blocked in Launcher custom commands.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::validate",
        });
    }
    if (entry.arguments.size() > 1024u || hasControlChars(entry.arguments) ||
        entry.arguments.find_first_of("&|<>`") != std::string::npos) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Custom command arguments contain disallowed shell metacharacters.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::validate",
        });
    }
    return Result<void>::ok();
}

CustomCommandsProvider::CustomCommandsProvider(
    std::filesystem::path storagePath,
    std::shared_ptr<ICustomCommandExecutor> executor)
    : storagePath_(std::move(storagePath))
    , executor_(std::move(executor)) {}

Result<void> CustomCommandsProvider::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    recoveredFromCorrupt_ = false;
    commands_.clear();

    std::error_code ec;
    if (!std::filesystem::exists(storagePath_, ec)) {
        return Result<void>::ok();
    }

    std::ifstream ifs(storagePath_, std::ios::binary);
    if (!ifs.is_open()) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Unable to open custom commands JSON file.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::load",
        });
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    ifs.close();

    const json parsed = json::parse(oss.str(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() ||
        !parsed.contains("commands") || !parsed["commands"].is_array()) {
        const auto bakPath = std::filesystem::path(storagePath_.wstring() + L".corrupt.bak");
        std::filesystem::remove(bakPath, ec);
        std::filesystem::rename(storagePath_, bakPath, ec);
        recoveredFromCorrupt_ = true;
        return saveLocked();
    }

    for (const auto& item : parsed["commands"]) {
        if (!item.is_object() ||
            !item.contains("id") || !item["id"].is_string() ||
            !item.contains("title") || !item["title"].is_string() ||
            !item.contains("executablePath") || !item["executablePath"].is_string()) {
            continue;
        }
        CustomCommandEntry entry;
        entry.id = item["id"].get<std::string>();
        entry.title = item["title"].get<std::string>();
        entry.description = item.value("description", std::string{});
        entry.executablePath = item["executablePath"].get<std::string>();
        entry.arguments = item.value("arguments", std::string{});
        entry.supportsElevation = item.value("supportsElevation", false);
        if (validateCustomCommandEntry(entry).hasValue()) {
            commands_.push_back(std::move(entry));
        }
    }

    return Result<void>::ok();
}

Result<void> CustomCommandsProvider::save() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return saveLocked();
}

Result<void> CustomCommandsProvider::saveLocked() const {
    std::error_code ec;
    if (storagePath_.has_parent_path()) {
        std::filesystem::create_directories(storagePath_.parent_path(), ec);
    }

    json root;
    root["schemaVersion"] = 1;
    root["commands"] = json::array();
    for (const auto& c : commands_) {
        root["commands"].push_back({
            {"id", c.id},
            {"title", c.title},
            {"description", c.description},
            {"executablePath", c.executablePath},
            {"arguments", c.arguments},
            {"supportsElevation", c.supportsElevation},
        });
    }

    const auto tmpPath = std::filesystem::path(storagePath_.wstring() + L".tmp");
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return Result<void>::err(Error{
                .code = ErrorCode::StorageError,
                .message = "Failed to open temporary file for custom commands.",
                .win32Error = 0,
                .context = "CustomCommandsProvider::save",
            });
        }
        const std::string dump = root.dump(2);
        ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        ofs.flush();
        if (!ofs.good()) {
            return Result<void>::err(Error{
                .code = ErrorCode::StorageError,
                .message = "Failed to flush custom commands JSON.",
                .win32Error = 0,
                .context = "CustomCommandsProvider::save",
            });
        }
    }

    std::filesystem::remove(storagePath_, ec);
    std::filesystem::rename(tmpPath, storagePath_, ec);
    if (ec) {
        return Result<void>::err(Error{
            .code = ErrorCode::StorageError,
            .message = "Failed to atomically replace custom commands file.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::save",
        });
    }
    return Result<void>::ok();
}

Result<void> CustomCommandsProvider::upsertCommand(CustomCommandEntry entry) {
    if (auto v = validateCustomCommandEntry(entry); !v) {
        return v;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(commands_.begin(), commands_.end(), [&](const CustomCommandEntry& e) {
        return e.id == entry.id;
    });
    if (it != commands_.end()) {
        *it = std::move(entry);
    } else {
        commands_.push_back(std::move(entry));
    }
    return saveLocked();
}

Result<void> CustomCommandsProvider::removeCommand(std::string_view commandId) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto oldSize = commands_.size();
    std::erase_if(commands_, [&](const CustomCommandEntry& e) { return e.id == commandId; });
    if (commands_.size() == oldSize) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Custom command was not found.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::removeCommand",
        });
    }
    return saveLocked();
}

std::vector<CustomCommandEntry> CustomCommandsProvider::listCommands() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return commands_;
}

bool CustomCommandsProvider::recoveredFromCorrupt() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return recoveredFromCorrupt_;
}

std::string CustomCommandsProvider::providerId() const {
    return std::string(kProviderId);
}

Result<std::vector<LauncherItem>> CustomCommandsProvider::collectItems(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<LauncherItem>>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Custom commands collection cancelled.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::collectItems",
        });
    }

    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LauncherItem> out;
    out.reserve(commands_.size());
    for (const auto& c : commands_) {
        LauncherItem item;
        item.id = "custom:" + c.id;
        item.kind = LauncherItemKind::CustomCommand;
        item.title = c.title;
        item.subtitle = c.description.empty() ? c.executablePath : c.description;
        item.executableOrUri = c.executablePath;
        item.arguments = c.arguments;
        item.iconCacheKey = c.executablePath;
        item.supportsElevation = c.supportsElevation;
        out.push_back(std::move(item));
    }
    return Result<std::vector<LauncherItem>>::ok(std::move(out));
}

Result<void> CustomCommandsProvider::executeItem(const LauncherItem& item, bool runElevated) {
    if (!executor_) {
        return Result<void>::err(Error{
            .code = ErrorCode::InternalError,
            .message = "Custom command executor is not configured.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::executeItem",
        });
    }

    CustomCommandEntry matched;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& c : commands_) {
            if (("custom:" + c.id) == item.id) {
                matched = c;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Custom command is no longer registered.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::executeItem",
        });
    }
    if (auto valid = validateCustomCommandEntry(matched); !valid) {
        return valid;
    }
    if (runElevated && !matched.supportsElevation) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Elevation is not enabled for this custom command.",
            .win32Error = 0,
            .context = "CustomCommandsProvider::executeItem",
        });
    }
    return executor_->launchExecutable(matched.executablePath, matched.arguments, runElevated);
}

} // namespace lcc::launcher
