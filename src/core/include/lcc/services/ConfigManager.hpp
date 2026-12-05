#pragma once

#include "lcc/contracts/Result.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

namespace lcc {

struct AppConfig {
    uint32_t schemaVersion{1};
    std::string theme{"dark"};
    bool reducedMotion{false};
    uint32_t telemetryIntervalMs{1000};
    bool startMinimized{false};
    std::string launcherHotkey{"Ctrl+Shift+Space"};

    bool operator==(const AppConfig&) const = default;
};

/// Thread-safe JSON configuration manager with atomic write and corrupt-file recovery.
class ConfigManager {
public:
    explicit ConfigManager(std::filesystem::path configPath = defaultConfigPath());

    /// Loads config from disk. Creates defaults if missing; backs up corrupt JSON to .corrupt.bak.
    Result<void> load();

    /// Atomically saves current config using a .tmp file and filesystem replace (MoveFileExW on Win32).
    Result<void> save() const;

    [[nodiscard]] AppConfig config() const;
    void setConfig(AppConfig config);

    [[nodiscard]] std::filesystem::path configPath() const;
    [[nodiscard]] bool recoveredFromCorrupt() const noexcept;

    [[nodiscard]] static std::filesystem::path defaultConfigPath();

private:
    Result<void> saveLocked() const;

    std::filesystem::path configPath_;
    AppConfig config_;
    bool recoveredFromCorrupt_{false};
    mutable std::mutex mutex_;
};

} // namespace lcc
