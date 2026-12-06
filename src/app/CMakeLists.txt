find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Svg)
find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_app_lib STATIC
    AppController.hpp
    AppController.cpp
    AuditViewModel.hpp
    AuditViewModel.cpp
    AutomationViewModel.hpp
    AutomationViewModel.cpp
    CleanerViewModel.hpp
    CleanerViewModel.cpp
    ConfirmDialogBridge.hpp
    ConfirmDialogBridge.cpp
    DashboardViewModel.hpp
    DashboardViewModel.cpp
    GamingViewModel.hpp
    GamingViewModel.cpp
    HardwareViewModel.hpp
    HardwareViewModel.cpp
    LauncherIconProvider.hpp
    LauncherIconProvider.cpp
    LauncherViewModel.hpp
    LauncherViewModel.cpp
    NavigationController.hpp
    NavigationController.cpp
    OptimizerViewModel.hpp
    OptimizerViewModel.cpp
    ProcessSortFilterProxyModel.hpp
    ProcessSortFilterProxyModel.cpp
    ProcessTableModel.hpp
    ProcessTableModel.cpp
    ProcessViewModel.hpp
    ProcessViewModel.cpp
    StartupViewModel.hpp
    StartupViewModel.cpp
    StorageAnalyzerViewModel.hpp
    StorageAnalyzerViewModel.cpp
    TrayController.hpp
    TrayController.cpp
    LccSvgIconProvider.hpp
    LccSvgIconProvider.cpp
    "${CMAKE_SOURCE_DIR}/resources/resources.qrc"
)

add_library(lcc::app_lib ALIAS lcc_app_lib)

set_target_properties(lcc_app_lib PROPERTIES
    AUTOMOC ON
    AUTORCC ON
)

target_include_directories(lcc_app_lib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_app_lib
    PUBLIC
        lcc::core
        lcc::dashboard
        lcc::hardware
        lcc::processes
        lcc::optimizer
        lcc::launcher
        lcc::automation
        lcc::gaming
        lcc::platform_win32
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
    PRIVATE
        nlohmann_json::nlohmann_json
        Qt6::Svg
        user32
        shell32
)

lcc_apply_compiler_options(lcc_app_lib)

add_executable(legion-ui WIN32
    main.cpp
    app.manifest
)

set_target_properties(legion-ui PROPERTIES
    AUTOMOC ON
)

target_link_libraries(legion-ui
    PRIVATE
        lcc::app_lib
        lcc::core
        lcc::platform_win32
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        lcc::ui_shell
        lcc_ui_shellplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
)

lcc_apply_compiler_options(legion-ui)

get_target_property(_qt6_qmake_exe Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_qt6_bin_dir "${_qt6_qmake_exe}" DIRECTORY)
find_program(LCC_WINDEPLOYQT_EXECUTABLE NAMES windeployqt HINTS "${_qt6_bin_dir}" REQUIRED)

add_custom_command(TARGET legion-ui POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        "$<TARGET_FILE:legion-ui>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for legion-ui"
)
