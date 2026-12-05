#pragma once

#include <string>

namespace lcc {

enum class LauncherItemKind { Application, File, LccCommand, CustomCommand };

/// All std::string fields (including filesystem paths and URIs) are UTF-8 encoded;
/// conversion to UTF-16 happens only in Layer 4 Win32 adapters.
struct LauncherItem {
    std::string id;
    LauncherItemKind kind{LauncherItemKind::Application};
    std::string title;
    std::string subtitle;        // UTF-8 path, command description, or category
    std::string executableOrUri; // UTF-8 .exe/.lnk/file path or internal action ID
    std::string arguments;       // UTF-8 arguments
    std::string iconCacheKey;    // UTF-8 cache key
    double frecencyScore{0.0};
    bool supportsElevation{false};
};

} // namespace lcc
