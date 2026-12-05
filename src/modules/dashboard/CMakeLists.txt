add_library(lcc_dashboard STATIC
    TelemetryHub.hpp
    TelemetryHub.cpp
)

add_library(lcc::dashboard ALIAS lcc_dashboard)

target_include_directories(lcc_dashboard
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_dashboard
    PUBLIC
        lcc::core
)

lcc_apply_compiler_options(lcc_dashboard)
