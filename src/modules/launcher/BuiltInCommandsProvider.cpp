#include "BuiltInCommandsProvider.hpp"

#include <algorithm>
#include <utility>

namespace lcc::launcher {

BuiltInCommandsProvider::BuiltInCommandsProvider() {
    auto addCmd = [&](std::string id, std::string title, std::string subtitle, std::string iconKey) {
        LauncherItem item;
        item.id = "cmd:" + id;
        item.kind = LauncherItemKind::LccCommand;
        item.title = std::move(title);
        item.subtitle = std::move(subtitle);
        item.executableOrUri = std::move(id);
        item.iconCacheKey = std::move(iconKey);
        item.supportsElevation = false;
        catalog_.push_back(std::move(item));
    };

    addCmd("lcc.nav.dashboard", "Open Dashboard", "Legion Control Center · Live System Telemetry", "lucide:layout-dashboard");
    addCmd("lcc.nav.hardware", "Open Hardware Monitor", "Legion Control Center · CPU, RAM, GPU, Storage Inventory", "lucide:cpu");
    addCmd("lcc.nav.processes", "Open Process Manager", "Legion Control Center · Running Processes & Inspector", "lucide:activity");
    addCmd("lcc.nav.optimizer", "Open Optimizer Hub", "Legion Control Center · Startup, Cleaner, Storage, Settings, Bloatware", "lucide:sliders-horizontal");
    addCmd("lcc.nav.audit", "Open Audit Log & Rollback", "Legion Control Center · System Changes & Verified Rollback", "lucide:scroll-text");
    addCmd("lcc.nav.settings", "Open Settings", "Legion Control Center · Preferences & Hotkeys", "lucide:settings");
    addCmd("lcc.action.refresh_launcher", "Refresh Launcher Index", "App Launcher · Rebuild Apps, Files & Commands Index", "lucide:refresh-cw");
}

void BuiltInCommandsProvider::setCommandHandler(std::string commandId, BuiltInCommandHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    handlers_[std::move(commandId)] = std::move(handler);
}

void BuiltInCommandsProvider::setDefaultHandler(std::function<Result<void>(std::string_view commandId)> handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    defaultHandler_ = std::move(handler);
}

std::string BuiltInCommandsProvider::providerId() const {
    return std::string(kProviderId);
}

Result<std::vector<LauncherItem>> BuiltInCommandsProvider::collectItems(std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return Result<std::vector<LauncherItem>>::err(Error{
            .code = ErrorCode::Cancelled,
            .message = "Built-in commands collection cancelled.",
            .win32Error = 0,
            .context = "BuiltInCommandsProvider::collectItems",
        });
    }
    return Result<std::vector<LauncherItem>>::ok(catalog_);
}

Result<void> BuiltInCommandsProvider::executeItem(const LauncherItem& item, bool runElevated) {
    if (runElevated) {
        return Result<void>::err(Error{
            .code = ErrorCode::InvalidArgument,
            .message = "Built-in LCC commands do not support UAC elevation.",
            .win32Error = 0,
            .context = "BuiltInCommandsProvider::executeItem",
        });
    }

    const bool known = std::any_of(catalog_.begin(), catalog_.end(), [&](const LauncherItem& c) {
        return c.executableOrUri == item.executableOrUri && c.kind == LauncherItemKind::LccCommand;
    });
    if (!known) {
        return Result<void>::err(Error{
            .code = ErrorCode::NotFound,
            .message = "Unknown built-in LCC command ID.",
            .win32Error = 0,
            .context = "BuiltInCommandsProvider::executeItem",
        });
    }

    BuiltInCommandHandler specific;
    std::function<Result<void>(std::string_view)> fallback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (auto it = handlers_.find(item.executableOrUri); it != handlers_.end()) {
            specific = it->second;
        }
        fallback = defaultHandler_;
    }

    if (specific) {
        return specific();
    }
    if (fallback) {
        return fallback(item.executableOrUri);
    }

    return Result<void>::err(Error{
        .code = ErrorCode::NotFound,
        .message = "No runtime handler is attached for this LCC command.",
        .win32Error = 0,
        .context = "BuiltInCommandsProvider::executeItem",
    });
}

} // namespace lcc::launcher
