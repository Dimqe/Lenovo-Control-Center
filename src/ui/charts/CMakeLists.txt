find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick)

set(CMAKE_AUTOMOC ON)

qt_add_qml_module(lcc_ui_charts
    URI LegionControlCenter.Charts
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/Charts"
    SOURCES
        LccLineChart.hpp
        LccLineChart.cpp
        LccSparkline.hpp
        LccSparkline.cpp
)

target_include_directories(lcc_ui_charts
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_ui_charts
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
)

lcc_apply_compiler_options(lcc_ui_charts)

add_library(lcc::ui_charts ALIAS lcc_ui_charts)
