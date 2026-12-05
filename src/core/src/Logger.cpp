#include "lcc/services/Logger.hpp"

#include <spdlog/sinks/rotating_file_sink.h>

#include <cstdlib>
#include <mutex>
#include <string>

namespace lcc {

namespace {
std::mutex g_loggerMutex;
std::shared_ptr<spdlog::logger> g_logger;
} // namespace

std::filesystem::path Logger::defaultLogDirectory() {
#if defined(_MSC_VER)
    char* localAppDataRaw = nullptr;
    size_t len = 0;
    if (_dupenv_s(&localAppDataRaw, &len, "LOCALAPPDATA") == 0 && localAppDataRaw != nullptr) {
        std::filesystem::path dir(localAppDataRaw);
        std::free(localAppDataRaw);
        return dir / "LegionControlCenter" / "logs";
    }
#else
    if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData != nullptr) {
        return std::filesystem::path(localAppData) / "LegionControlCenter" / "logs";
    }
#endif
    return std::filesystem::temp_directory_path() / "LegionControlCenter" / "logs";
}

Result<void> Logger::init(
    const std::filesystem::path& logDirectory,
    std::string_view loggerName) {
    std::lock_guard<std::mutex> lock(g_loggerMutex);

    if (loggerName.empty()) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Logger name cannot be empty",
            0,
            "Logger::init"
        });
    }

    std::error_code ec;
    std::filesystem::create_directories(logDirectory, ec);
    if (ec) {
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to create log directory",
            static_cast<uint32_t>(ec.value()),
            ec.message()
        });
    }

    try {
        const std::string nameStr(loggerName);
        const auto logFile = logDirectory / (nameStr + ".log");

        if (g_logger) {
            spdlog::drop(g_logger->name());
            g_logger.reset();
        }
        if (spdlog::get(nameStr)) {
            spdlog::drop(nameStr);
        }

        auto sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            logFile.string(), kMaxFileSizeBytes, kMaxFiles);
        auto logger = std::make_shared<spdlog::logger>(nameStr, std::move(sink));
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [%t] %v");
        logger->set_level(spdlog::level::info);
        logger->flush_on(spdlog::level::warn);

        spdlog::register_logger(logger);
        g_logger = std::move(logger);
        return Result<void>::ok();
    } catch (const spdlog::spdlog_ex& ex) {
        return Result<void>::err(Error{
            ErrorCode::StorageError,
            "Failed to initialize spdlog rotating logger",
            0,
            ex.what()
        });
    }
}

void Logger::shutdown() {
    std::lock_guard<std::mutex> lock(g_loggerMutex);
    if (g_logger) {
        g_logger->flush();
        spdlog::drop(g_logger->name());
        g_logger.reset();
    }
}

std::shared_ptr<spdlog::logger> Logger::get() {
    std::lock_guard<std::mutex> lock(g_loggerMutex);
    return g_logger;
}

} // namespace lcc
