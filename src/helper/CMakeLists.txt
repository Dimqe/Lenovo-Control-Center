find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_helper_lib STATIC
    HelperServer.hpp
    HelperServer.cpp
    handlers/SensorBridgeServiceHandler.hpp
    handlers/SensorBridgeServiceHandler.cpp
    handlers/ProcessControlHandler.hpp
    handlers/ProcessControlHandler.cpp
    handlers/StartupHandler.hpp
    handlers/StartupHandler.cpp
    handlers/TempCleanerHandler.hpp
    handlers/TempCleanerHandler.cpp
    handlers/MachineSettingsHandler.hpp
    handlers/MachineSettingsHandler.cpp
)

add_library(lcc::helper_lib ALIAS lcc_helper_lib)

target_include_directories(lcc_helper_lib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_helper_lib
    PUBLIC
        lcc::ipc
        lcc::core
        lcc::processes
        lcc::optimizer
    PRIVATE
        nlohmann_json::nlohmann_json
        advapi32
)

lcc_apply_compiler_options(lcc_helper_lib)

add_library(lcc_privileged_client STATIC
    PrivilegedActionClient.hpp
    PrivilegedActionClient.cpp
)

add_library(lcc::privileged_client ALIAS lcc_privileged_client)

target_include_directories(lcc_privileged_client
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_privileged_client
    PUBLIC
        lcc::ipc
        lcc::core
    PRIVATE
        shell32
        advapi32
)

lcc_apply_compiler_options(lcc_privileged_client)

add_executable(legion-helper WIN32
    main.cpp
    helper.manifest
)

target_link_libraries(legion-helper
    PRIVATE
        lcc::helper_lib
        lcc::ipc
        lcc::core
        shell32
        advapi32
)

# Suppress MSVC linker's default asInvoker UAC snippet so helper.manifest (requireAdministrator)
# is the sole authoritative embedded UAC manifest without mt.exe merge conflicts.
target_link_options(legion-helper
    PRIVATE
        "/MANIFESTUAC:NO"
)

lcc_apply_compiler_options(legion-helper)
