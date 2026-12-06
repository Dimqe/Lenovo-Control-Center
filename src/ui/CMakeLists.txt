find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)

set(CMAKE_AUTOMOC ON)

add_subdirectory(charts)

qt_add_qml_module(lcc_ui_shell
    URI LegionControlCenter.Shell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/Shell"
    IMPORTS
        LegionControlCenter.DesignSystem
        LegionControlCenter.Components
        LegionControlCenter.Charts
        LegionControlCenter.Pages
    QML_FILES
        qml/Shell/CustomTitleBar.qml
        qml/Shell/StatusBar.qml
        qml/Shell/LauncherWindow.qml
        qml/Shell/MainWindow.qml
)

target_link_libraries(lcc_ui_shell
    PRIVATE
        lcc::ui_design_system
        lcc::ui_components
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        Qt6::Quick
        Qt6::QuickControls2
)

add_library(lcc::ui_shell ALIAS lcc_ui_shell)

qt_add_qml_module(lcc_ui_pages
    URI LegionControlCenter.Pages
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/Pages"
    IMPORTS
        LegionControlCenter.DesignSystem
        LegionControlCenter.Components
        LegionControlCenter.Charts
    QML_FILES
        qml/Pages/AuditPage.qml
        qml/Pages/AutomationPage.qml
        qml/Pages/Automation/RuleBuilderPanel.qml
        qml/Pages/Automation/ScriptPreviewDialog.qml
        qml/Pages/Automation/LiveConsolePanel.qml
        qml/Pages/DashboardPage.qml
        qml/Pages/GamingPage.qml
        qml/Pages/Gaming/GameLibraryPanel.qml
        qml/Pages/Gaming/GameProfileEditorPanel.qml
        qml/Pages/Gaming/SessionHistoryPanel.qml
        qml/Pages/HardwarePage.qml
        qml/Pages/OptimizerPage.qml
        qml/Pages/ProcessesPage.qml
        qml/Pages/Processes/ProcessInspectorDrawer.qml
        qml/Pages/Optimizer/StartupTab.qml
        qml/Pages/Optimizer/CleanerTab.qml
        qml/Pages/Optimizer/StorageTab.qml
        qml/Pages/Optimizer/SettingsTab.qml
        qml/Pages/Optimizer/BloatwareTab.qml
        qml/Pages/Settings/CustomCommandsSection.qml
)

target_link_libraries(lcc_ui_pages
    PRIVATE
        lcc::ui_design_system
        lcc::ui_components
        lcc::ui_charts
        lcc_ui_chartsplugin
        Qt6::Quick
        Qt6::QuickControls2
)

add_library(lcc::ui_pages ALIAS lcc_ui_pages)

set_source_files_properties(qml/DesignSystem/Theme.qml PROPERTIES
    QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(lcc_ui_design_system
    URI LegionControlCenter.DesignSystem
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/DesignSystem"
    QML_FILES
        qml/DesignSystem/Theme.qml
)

add_library(lcc::ui_design_system ALIAS lcc_ui_design_system)

qt_add_qml_module(lcc_ui_components
    URI LegionControlCenter.Components
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LegionControlCenter/Components"
    IMPORTS
        LegionControlCenter.DesignSystem
        LegionControlCenter.Charts
    QML_FILES
        qml/Components/LccIcon.qml
        qml/Components/LccButton.qml
        qml/Components/LccCard.qml
        qml/Components/LccBadge.qml
        qml/Components/LccInput.qml
        qml/Components/LccToggle.qml
        qml/Components/LccSelect.qml
        qml/Components/LccToast.qml
        qml/Components/LccEmptyState.qml
        qml/Components/LccDataTable.qml
        qml/Components/LccConfirmDialog.qml
        qml/Components/LccSidebarNav.qml
        qml/Components/KpiMetricCard.qml
)

target_link_libraries(lcc_ui_components
    PRIVATE
        lcc::ui_design_system
        lcc::ui_charts
        lcc_ui_chartsplugin
        Qt6::Quick
        Qt6::QuickControls2
)

add_library(lcc::ui_components ALIAS lcc_ui_components)
