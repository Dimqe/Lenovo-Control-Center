find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_processes STATIC
    ProtectedProcessGuard.hpp
    ProtectedProcessGuard.cpp
    ProcessSnapshotService.hpp
    ProcessSnapshotService.cpp
)

add_library(lcc::processes ALIAS lcc_processes)

target_include_directories(lcc_processes
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_processes
    PUBLIC
        lcc::core
    PRIVATE
        nlohmann_json::nlohmann_json
)

lcc_apply_compiler_options(lcc_processes)
