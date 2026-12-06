#pragma once

#include "lcc/contracts/ILauncherProvider.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::launcher {

struct CustomCommandEntry {
    std::string id;
    std::string title;
    std::string description;
    std::string executablePath; // Absolute path to an executable (no shell interpreters / no "..")
    std::string arguments;      // Optional arguments (no shell chaining metacharacters)
    bool supportsElevation{false};
};

/// Validates a custom command entry against traversal, shell interpreters, and metacharacters.
[[nodiscard]] Result<void> validateCustomCommandEntry(const CustomCommandEntry& entry);

/// Layer 3 abstract executor implemented by Layer 4 platform code (canonical path & reparse guard).
class ICustomCommandExecutor {
public:
    virtual ~ICustomCommandExecutor() = default;

    [[nodiscard]] virtual Result<void> launchExecutable(
        std::string_view executablePath,
        std::string_view arguments,
        bool runElevated) = 0;
};

/// Layer 3 ILauncherProvider for user-defined custom commands stored in atomic JSON.
/// Recovers cleanly from corrupt JSON by quarantining to `.corrupt.bak`.
class CustomCommandsProvider final : public ILauncherProvider {
public:
    static constexpr std::string_view kProviderId = "lcc.custom_commands";

    CustomCommandsProvider(
        std::filesystem::path storagePath,
        std::shared_ptr<ICustomCommandExecutor> executor = nullptr);

    ~CustomCommandsProvider() override = default;

    [[nodiscard]] Result<void> load();
    [[nodiscard]] Result<void> save() const;
    [[nodiscard]] Result<void> upsertCommand(CustomCommandEntry entry);
    [[nodiscard]] Result<void> removeCommand(std::string_view commandId);
    [[nodiscard]] std::vector<CustomCommandEntry> listCommands() const;
    [[nodiscard]] bool recoveredFromCorrupt() const noexcept;

    [[nodiscard]] std::string providerId() const override;
    [[nodiscard]] Result<std::vector<LauncherItem>> collectItems(std::stop_token stopToken) override;
    [[nodiscard]] Result<void> executeItem(const LauncherItem& item, bool runElevated) override;

private:
    Result<void> saveLocked() const;

    std::filesystem::path storagePath_;
    std::shared_ptr<ICustomCommandExecutor> executor_;
    mutable std::mutex mutex_;
    std::vector<CustomCommandEntry> commands_;
    bool recoveredFromCorrupt_{false};
};

} // namespace lcc::launcher
