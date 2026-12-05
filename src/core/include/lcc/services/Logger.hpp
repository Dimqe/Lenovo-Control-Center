#pragma once

#include "lcc/contracts/Result.hpp"

#include <spdlog/spdlog.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string_view>

namespace lcc {

/// Manages rotating file logging via spdlog (5 MB x 5 files).
class Logger {
public:
    static constexpr size_t kMaxFileSizeBytes = 5ULL * 1024ULL * 1024ULL;
    static constexpr size_t kMaxFiles = 5;

    static Result<void> init(
        const std::filesystem::path& logDirectory = defaultLogDirectory(),
        std::string_view loggerName = "legion-ui");

    static void shutdown();

    [[nodiscard]] static std::shared_ptr<spdlog::logger> get();

    [[nodiscard]] static std::filesystem::path defaultLogDirectory();
};

} // namespace lcc
