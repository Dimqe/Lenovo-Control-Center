find_package(spdlog CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(lcc_core STATIC
    include/lcc/contracts/AuditTypes.hpp
    include/lcc/contracts/AutomationTypes.hpp
    include/lcc/contracts/Error.hpp
    include/lcc/contracts/GamingTypes.hpp
    include/lcc/contracts/IAutomationAction.hpp
    include/lcc/contracts/IAutomationTrigger.hpp
    include/lcc/contracts/IAuditRepository.hpp
    include/lcc/contracts/IGameDetector.hpp
    include/lcc/contracts/IGameOverlayHost.hpp
    include/lcc/contracts/IIpcChannel.hpp
    include/lcc/contracts/ILauncherProvider.hpp
    include/lcc/contracts/IPrivilegedActionClient.hpp
    include/lcc/contracts/IProcessAdapter.hpp
    include/lcc/contracts/IRollbackHandler.hpp
    include/lcc/contracts/ISensorProvider.hpp
    include/lcc/contracts/ITelemetryHub.hpp
    include/lcc/contracts/LauncherTypes.hpp
    include/lcc/contracts/ProcessTypes.hpp
    include/lcc/contracts/Result.hpp
    include/lcc/contracts/TelemetryTypes.hpp
    include/lcc/services/ActionCoordinator.hpp
    include/lcc/services/ConfigManager.hpp
    include/lcc/services/Database.hpp
    include/lcc/services/EventBus.hpp
    include/lcc/services/Logger.hpp
    include/lcc/services/RingBuffer.hpp
    include/lcc/services/RollbackEngine.hpp
    include/lcc/services/SqliteAuditRepository.hpp
    src/ActionCoordinator.cpp
    src/ConfigManager.cpp
    src/Database.cpp
    src/EventBus.cpp
    src/Logger.cpp
    src/RollbackEngine.cpp
    src/SqliteAuditRepository.cpp
)

add_library(lcc::core ALIAS lcc_core)

target_include_directories(lcc_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(lcc_core
    PUBLIC
        spdlog::spdlog
        fmt::fmt
        nlohmann_json::nlohmann_json
    PRIVATE
        unofficial::sqlite3::sqlite3
)

lcc_apply_compiler_options(lcc_core)
