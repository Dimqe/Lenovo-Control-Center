find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(lcc_launcher STATIC
    BuiltInCommandsProvider.hpp
    BuiltInCommandsProvider.cpp
    CustomCommandsProvider.hpp
    CustomCommandsProvider.cpp
    FrecencyRepository.hpp
    FrecencyRepository.cpp
    FuzzyFrecencyRanker.hpp
    FuzzyFrecencyRanker.cpp
    HotkeyManager.hpp
    HotkeyManager.cpp
    LauncherService.hpp
    LauncherService.cpp
)

add_library(lcc::launcher ALIAS lcc_launcher)

target_include_directories(lcc_launcher
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_launcher
    PUBLIC
        lcc::core
    PRIVATE
        nlohmann_json::nlohmann_json
        unofficial::sqlite3::sqlite3
)

lcc_apply_compiler_options(lcc_launcher)
