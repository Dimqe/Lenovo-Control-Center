find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_optimizer STATIC
    BloatwareDetector.hpp
    BloatwareDetector.cpp
    CleanerService.hpp
    CleanerService.cpp
    SettingsEngine.hpp
    SettingsEngine.cpp
    StartupService.hpp
    StartupService.cpp
    StorageAnalyzerService.hpp
    StorageAnalyzerService.cpp
)

add_library(lcc::optimizer ALIAS lcc_optimizer)

target_include_directories(lcc_optimizer
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_optimizer
    PUBLIC
        lcc::core
    PRIVATE
        nlohmann_json::nlohmann_json
)

lcc_apply_compiler_options(lcc_optimizer)
