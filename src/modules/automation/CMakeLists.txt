find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_automation STATIC
    AutomationInterfaces.hpp
    ScriptApproval.hpp
    ScriptApproval.cpp
    AutomationTriggers.hpp
    AutomationTriggers.cpp
    AutomationActions.hpp
    AutomationActions.cpp
    AutomationEngine.hpp
    AutomationEngine.cpp
)

add_library(lcc::automation ALIAS lcc_automation)

target_include_directories(lcc_automation
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_automation
    PUBLIC
        lcc::core
        lcc::launcher
        lcc::processes
    PRIVATE
        nlohmann_json::nlohmann_json
)

lcc_apply_compiler_options(lcc_automation)
