#include "lcc/services/ConfigManager.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <system_error>
#include <utility>

namespace lcc {

namespace {

nlohmann::json toJson(const AppConfig& cfg) {
    return nlohmann::json{
        {"schemaVersion", cfg.schemaVersion},
        {"theme", cfg.theme},
        {"reducedMotion", cfg.reducedMotion},
        {"telemetryIntervalMs", cfg.telemetryIntervalMs},
        {"startMinimized", cfg.startMinimized},
        {"launcherHotkey", cfg.launcherHotkey}
    };
}

AppConfig fromJson(const nlohmann::json& j) {
    AppConfig cfg;
    if (!j.is_object()) {
        throw nlohmann::json::type_error::create(302, "Root JSON value must be an object", &j);
    }
    if (j.contains("schemaVersion")) {
        cfg.schemaVersion = j.at("schemaVersion").get<uint32_t>();
    }
    if (j.contains("theme")) {
        cfg.theme = j.at("theme").get<std::string>();
    }
    if (j.contains("reducedMotion")) {
        cfg.reducedMotion = j.at("reducedMotion").get<bool>();
    }
    if (j.contains("telemetryIntervalMs")) {
        cfg.telemetryIntervalMs = j.at("telemetryIntervalMs").get<uint32_t>();
    }
    if (j.contains("startMinimized")) {
        cfg.startMinimized = j.at("startMinimized").get<bool>();
    }
    if (j.contains("launcherHotkey")) {
        cfg.launcherHotkey = j.at("launcherHotkey").get<std::string>();
    }
    return cfg;
}

} // namespace

std::filesystem::path ConfigManager::defaultConfigPath() {
#if defined(_MSC_VER)
    char* localAppDataRaw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&localAppDataRaw, &len, "LOCALAPPDATA") == 0 && localAppDataRaw != nullptr) {
        std::filesystem::path dir(localAppDataRaw);
        std::free(localAppDataRaw);
        return dir / "LegionControlCenter" / "config.json";
    }
#else
    if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData != nullptr) {
        return std::filesystem::path(localAppData) / "LegionControlCenter" / "config.json";
    }
#endif
    return std::filesystem::temp_directory_path() / "LegionControlCenter" / "config.json";
}

ConfigManager::ConfigManager(std::filesystem::path configPath)
    : configPath_(std::move(configPath)) {}

Result<void> ConfigManager::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    recoveredFromCorrupt_ = false;

    std::error_code ec;
    const bool exists = std::filesystem::exists(configPath_, ec);
    if (ec) {
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to inspect config path",
            static_cast<uint32_t>(ec.value()),
            ec.message()
        });
    }

    if (!exists) {
        config_ = AppConfig{};
        return saveLocked();
    }

    try {
        std::ifstream input(configPath_, std::ios::binary);
        if (!input.is_open()) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to open config file for reading",
                0,
                configPath_.string()
            });
        }

        nlohmann::json parsed = nlohmann::json::parse(input);
        config_ = fromJson(parsed);
        return Result<void>::ok();
    } catch (const nlohmann::json::exception&) {
        std::filesystem::path backupPath = configPath_;
        backupPath += ".corrupt.bak";

        std::error_code backupEc;
        std::filesystem::remove(backupPath, backupEc);
        backupEc.clear();
        std::filesystem::rename(configPath_, backupPath, backupEc);
        if (backupEc) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to back up corrupt config file",
                static_cast<uint32_t>(backupEc.value()),
                backupEc.message()
            });
        }

        config_ = AppConfig{};
        recoveredFromCorrupt_ = true;
        return saveLocked();
    }
}

Result<void> ConfigManager::save() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return saveLocked();
}

Result<void> ConfigManager::saveLocked() const {
    std::error_code ec;
    const auto parent = configPath_.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to create config directory",
                static_cast<uint32_t>(ec.value()),
                ec.message()
            });
        }
    }

    std::filesystem::path tempPath = configPath_;
    tempPath += ".tmp";

    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed to open temporary config file for writing",
                0,
                tempPath.string()
            });
        }

        const std::string serialized = toJson(config_).dump(2) + "\n";
        output.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        output.flush();
        if (!output.good()) {
            return Result<void>::err(Error{
                ErrorCode::StorageError,
                "Failed while writing temporary config file",
                0,
                tempPath.string()
            });
        }
    }

    // std::filesystem::rename on Windows MSVC STL invokes MoveFileExW with MOVEFILE_REPLACE_EXISTING.
    std::filesystem::rename(tempPath, configPath_, ec);
    if (ec) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to atomically replace config file",
            static_cast<uint32_t>(ec.value()),
            ec.message()
        });
    }

    return Result<void>::ok();
}

AppConfig ConfigManager::config() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

void ConfigManager::setConfig(AppConfig config) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = std::move(config);
}

std::filesystem::path ConfigManager::configPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return configPath_;
}

bool ConfigManager::recoveredFromCorrupt() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return recoveredFromCorrupt_;
}

} // namespace lcc
