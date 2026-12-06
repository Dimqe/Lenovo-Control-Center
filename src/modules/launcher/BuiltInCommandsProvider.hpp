#pragma once

#include "lcc/contracts/ILauncherProvider.hpp"

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lcc::launcher {

using BuiltInCommandHandler = std::function<Result<void>()>;

/// Layer 3 ILauncherProvider exposing typed built-in Legion Control Center commands
/// (navigation, index refresh, diagnostics). Zero shell execution.
class BuiltInCommandsProvider final : public ILauncherProvider {
public:
    static constexpr std::string_view kProviderId = "lcc.builtin_commands";

    BuiltInCommandsProvider();
    ~BuiltInCommandsProvider() override = default;

    /// Registers or overrides a typed handler for an allowlisted built-in command ID
    /// (e.g. "lcc.nav.dashboard", "lcc.nav.optimizer", "lcc.action.refresh_launcher").
    void setCommandHandler(std::string commandId, BuiltInCommandHandler handler);

    /// Registers a default fallback handler invoked for any built-in command without
    /// a dedicated handler (useful for routing navigation IDs to NavigationController in LCC-022).
    void setDefaultHandler(std::function<Result<void>(std::string_view commandId)> handler);

    [[nodiscard]] std::string providerId() const override;
    [[nodiscard]] Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) override;
    [[nodiscard]] Result<void> executeItem(const LauncherItem& item, bool runElevated) override;

private:
    std::vector<LauncherItem> catalog_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, BuiltInCommandHandler> handlers_;
    std::function<Result<void>(std::string_view)> defaultHandler_;
};

} // namespace lcc::launcher
