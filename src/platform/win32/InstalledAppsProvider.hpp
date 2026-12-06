#pragma once

#include "CustomCommandsProvider.hpp"
#include "ShellIconCache.hpp"
#include "lcc/contracts/ILauncherProvider.hpp"

#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::platform::win32 {

/// Layer 4 ILauncherProvider indexing Start Menu `.lnk` shortcuts via `IShellLinkW`,
/// plus implementing `ICustomCommandExecutor` with strict canonical path + reparse-point
/// TOCTOU validation before launching via `ShellExecuteExW` (zero `cmd.exe /c`).
class InstalledAppsProvider final
    : public ILauncherProvider
    , public launcher::ICustomCommandExecutor {
public:
    static constexpr std::string_view kProviderId = "win32.installed_apps";

    explicit InstalledAppsProvider(
        std::shared_ptr<ShellIconCache> iconCache = nullptr,
        std::vector<std::filesystem::path> overrideScanDirs = {});

    ~InstalledAppsProvider() override = default;

    InstalledAppsProvider(const InstalledAppsProvider&) = delete;
    InstalledAppsProvider& operator=(const InstalledAppsProvider&) = delete;

    [[nodiscard]] std::string providerId() const override;
    [[nodiscard]] Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) override;
    [[nodiscard]] Result<void> executeItem(const LauncherItem& item, bool runElevated) override;

    [[nodiscard]] Result<void> launchExecutable(
        std::string_view executablePath,
        std::string_view arguments,
        bool runElevated) override;

    /// Pure security helper exposed for tests: checks if an executable path is blocked
    /// (shell interpreters, uninstallers, traversal, non-exe).
    [[nodiscard]] static bool isSafeAppExecutablePath(std::string_view pathUtf8) noexcept;

private:
    std::shared_ptr<ShellIconCache> iconCache_;
    std::vector<std::filesystem::path> overrideScanDirs_;
};

} // namespace lcc::platform::win32
