#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lcc {

enum class GameSource { Steam, Epic, XboxStore, Manual };

/// All std::string fields (including installDir and executablePaths) are UTF-8
/// encoded; conversion to UTF-16 happens only in Layer 4 Win32 adapters.
struct GameEntry {
    std::string id;
    std::string title;
    GameSource source{GameSource::Manual};
    std::string installDir;                   // UTF-8 installation directory path
    std::vector<std::string> executablePaths; // UTF-8 paths; supports multiple binaries / launcher
    std::string profileId;                    // UTF-8 "" or personal profile ID
};

enum class GameSessionEventType { Started, Exited };

struct GameSessionEvent {
    GameEntry game;
    GameSessionEventType type{GameSessionEventType::Started};
    uint32_t rootPid{0};
    uint64_t creationTimeFileTime{0};
    int64_t utcTimestampMs{0};
};

enum class HudPosition { TopLeft, TopRight, BottomLeft, BottomRight };

struct HudConfig {
    bool enabled{false};
    HudPosition position{HudPosition::TopLeft};
    double opacity{0.85};
    bool showCpu{true};
    bool showGpu{true};
    bool showRam{true};
    bool showFps{false};
    bool showSessionTimer{true};
};

struct HudMetricsSnapshot {
    double cpuPercent{0.0};
    double cpuTempC{0.0};
    bool cpuTempValid{false};
    double gpuPercent{0.0};
    double gpuTempC{0.0};
    bool gpuTempValid{false};
    uint32_t gpuClockMhz{0};
    double ramUsedGb{0.0};
    double fps{0.0};
    bool fpsValid{false};
    int64_t sessionElapsedSeconds{0};
};

} // namespace lcc
