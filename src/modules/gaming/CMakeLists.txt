find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(lcc_gaming STATIC
    SteamLibraryParser.hpp
    SteamLibraryParser.cpp
    EpicManifestParser.hpp
    EpicManifestParser.cpp
    PresentMonProvider.hpp
    PresentMonProvider.cpp
    SessionStatsService.hpp
    SessionStatsService.cpp
    GameDetector.hpp
    GameDetector.cpp
    GameProfileLifecycle.hpp
    GameProfileLifecycle.cpp
)

add_library(lcc::gaming ALIAS lcc_gaming)

target_include_directories(lcc_gaming
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_gaming
    PUBLIC
        lcc::core
        lcc::processes
        lcc::automation
    PRIVATE
        nlohmann_json::nlohmann_json
        unofficial::sqlite3::sqlite3
)

lcc_apply_compiler_options(lcc_gaming)
