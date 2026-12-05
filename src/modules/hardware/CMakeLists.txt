find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_hardware STATIC
    HardwareTypes.hpp
    HardwareInventoryService.hpp
    HardwareInventoryService.cpp
)

add_library(lcc::hardware ALIAS lcc_hardware)

target_include_directories(lcc_hardware
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_hardware
    PUBLIC
        lcc::core
    PRIVATE
        nlohmann_json::nlohmann_json
)

lcc_apply_compiler_options(lcc_hardware)
