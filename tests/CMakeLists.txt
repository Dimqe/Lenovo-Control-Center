find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(test_core_foundation
    unit/test_core_foundation.cpp
    mocks/MockAuditRepository.hpp
    mocks/MockAutomationAction.hpp
    mocks/MockAutomationTrigger.hpp
    mocks/MockGameDetector.hpp
    mocks/MockGameOverlayHost.hpp
    mocks/MockIpcChannel.hpp
    mocks/MockLauncherProvider.hpp
    mocks/MockPrivilegedActionClient.hpp
    mocks/MockProcessAdapter.hpp
    mocks/MockRollbackHandler.hpp
    mocks/MockSensorProvider.hpp
    mocks/MockTelemetryHub.hpp
)

target_include_directories(test_core_foundation
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_core_foundation
    PRIVATE
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_core_foundation)

gtest_discover_tests(test_core_foundation)

add_executable(test_event_bus
    unit/test_event_bus.cpp
)

target_include_directories(test_event_bus
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_event_bus
    PRIVATE
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_event_bus)

gtest_discover_tests(test_event_bus)

add_executable(test_database
    unit/test_database.cpp
)

target_include_directories(test_database
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_database
    PRIVATE
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_database)

gtest_discover_tests(test_database)

add_executable(test_sqlite_audit
    unit/test_sqlite_audit.cpp
)

target_include_directories(test_sqlite_audit
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_sqlite_audit
    PRIVATE
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_sqlite_audit)

gtest_discover_tests(test_sqlite_audit)

add_executable(test_ipc_security
    integration/test_ipc_security.cpp
)

target_include_directories(test_ipc_security
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_ipc_security
    PRIVATE
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_ipc_security)

gtest_discover_tests(test_ipc_security)

add_executable(test_rollback_engine
    integration/test_rollback_engine.cpp
)

target_include_directories(test_rollback_engine
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_rollback_engine
    PRIVATE
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_rollback_engine)

gtest_discover_tests(test_rollback_engine)

add_executable(test_helper_server
    integration/test_helper_server.cpp
)

add_dependencies(test_helper_server
    legion-helper
    legion-ui
)

target_include_directories(test_helper_server
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(test_helper_server
    PRIVATE
        LCC_HELPER_EXE_PATH="$<TARGET_FILE:legion-helper>"
        LCC_UI_EXE_PATH="$<TARGET_FILE:legion-ui>"
)

target_link_libraries(test_helper_server
    PRIVATE
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_helper_server)

gtest_discover_tests(test_helper_server)

add_executable(test_privileged_action_client
    integration/test_privileged_action_client.cpp
)

target_include_directories(test_privileged_action_client
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_privileged_action_client
    PRIVATE
        lcc::privileged_client
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_privileged_action_client)

gtest_discover_tests(test_privileged_action_client)

add_executable(test_telemetry_hub
    unit/test_telemetry_hub.cpp
)

target_include_directories(test_telemetry_hub
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_telemetry_hub
    PRIVATE
        lcc::dashboard
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_telemetry_hub)

gtest_discover_tests(test_telemetry_hub)

add_executable(test_winapi_telemetry
    integration/test_winapi_telemetry.cpp
)

target_include_directories(test_winapi_telemetry
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_winapi_telemetry
    PRIVATE
        lcc::platform_win32
        lcc::dashboard
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_winapi_telemetry)

gtest_discover_tests(test_winapi_telemetry)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Svg Test QuickTest)

add_executable(test_single_instance
    unit/test_single_instance.cpp
)

target_include_directories(test_single_instance
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_single_instance
    PRIVATE
        lcc::app_lib
        lcc::core
        lcc::platform_win32
        lcc::ui_shell
        lcc_ui_shellplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::Test
        GTest::gtest
        GTest::gmock
        user32
)

lcc_apply_compiler_options(test_single_instance)

get_target_property(_qt6_qmake_exe Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_qt6_bin_dir "${_qt6_qmake_exe}" DIRECTORY)
find_program(LCC_WINDEPLOYQT_EXECUTABLE NAMES windeployqt HINTS "${_qt6_bin_dir}" REQUIRED)

add_custom_command(TARGET test_single_instance POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        "$<TARGET_FILE:test_single_instance>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_single_instance"
)

gtest_discover_tests(test_single_instance)

add_executable(test_svg_icon_provider
    unit/test_svg_icon_provider.cpp
)

target_include_directories(test_svg_icon_provider
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_svg_icon_provider
    PRIVATE
        lcc::app_lib
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Svg
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_svg_icon_provider)

add_custom_command(TARGET test_svg_icon_provider POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_svg_icon_provider>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_svg_icon_provider"
)

gtest_discover_tests(test_svg_icon_provider)

add_executable(test_navigation_controller
    unit/test_navigation_controller.cpp
)

target_include_directories(test_navigation_controller
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_navigation_controller
    PRIVATE
        lcc::app_lib
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Svg
        Qt6::Test
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_navigation_controller)

add_custom_command(TARGET test_navigation_controller POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_navigation_controller>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_navigation_controller"
)

gtest_discover_tests(test_navigation_controller)

add_executable(tst_base_components
    qml/tst_base_components.cpp
)

set_target_properties(tst_base_components PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_base_components
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_base_components
    PRIVATE
        lcc::app_lib
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_base_components)

add_custom_command(TARGET tst_base_components POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_base_components>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_base_components"
)

add_test(
    NAME tst_base_components
    COMMAND tst_base_components -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_base_components.qml"
)

add_executable(tst_confirm_and_table
    qml/tst_confirm_and_table.cpp
)

set_target_properties(tst_confirm_and_table PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_confirm_and_table
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_confirm_and_table
    PRIVATE
        lcc::app_lib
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
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_confirm_and_table)

add_custom_command(TARGET tst_confirm_and_table POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_confirm_and_table>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_confirm_and_table"
)

add_test(
    NAME tst_confirm_and_table
    COMMAND tst_confirm_and_table -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_confirm_and_table.qml"
)

add_executable(tst_audit_page
    qml/tst_audit_page.cpp
)

set_target_properties(tst_audit_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_audit_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_audit_page
    PRIVATE
        lcc::app_lib
        lcc::core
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
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_audit_page)

add_custom_command(TARGET tst_audit_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_audit_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_audit_page"
)

add_test(
    NAME tst_audit_page
    COMMAND tst_audit_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_audit_page.qml"
)

add_executable(test_nvml_provider
    integration/test_nvml_provider.cpp
)

target_include_directories(test_nvml_provider
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_nvml_provider
    PRIVATE
        lcc::platform_win32
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_nvml_provider)

gtest_discover_tests(test_nvml_provider)

add_executable(tst_charts
    qml/tst_charts.cpp
)

set_target_properties(tst_charts PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_charts
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_charts
    PRIVATE
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_charts)

add_custom_command(TARGET tst_charts POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_charts>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_charts"
)

add_test(
    NAME tst_charts
    COMMAND tst_charts -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_charts.qml"
)

add_executable(test_dashboard_vm
    unit/test_dashboard_vm.cpp
)

target_include_directories(test_dashboard_vm
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_dashboard_vm
    PRIVATE
        lcc::app_lib
        lcc::dashboard
        lcc::core
        Qt6::Core
        Qt6::Test
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_dashboard_vm)

add_custom_command(TARGET test_dashboard_vm POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_dashboard_vm>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_dashboard_vm"
)

gtest_discover_tests(test_dashboard_vm)

add_executable(test_smbios_parser
    unit/test_smbios_parser.cpp
)

target_include_directories(test_smbios_parser
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_smbios_parser
    PRIVATE
        lcc::platform_win32
        lcc::hardware
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_smbios_parser)

gtest_discover_tests(test_smbios_parser)

add_executable(test_hardware_vm
    unit/test_hardware_vm.cpp
)

target_include_directories(test_hardware_vm
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_hardware_vm
    PRIVATE
        lcc::app_lib
        lcc::hardware
        lcc::core
        Qt6::Core
        Qt6::Test
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_hardware_vm)

add_custom_command(TARGET test_hardware_vm POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_hardware_vm>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_hardware_vm"
)

gtest_discover_tests(test_hardware_vm)

add_executable(tst_hardware_page
    qml/tst_hardware_page.cpp
)

set_target_properties(tst_hardware_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_hardware_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_hardware_page
    PRIVATE
        lcc::app_lib
        lcc::hardware
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_hardware_page)

add_custom_command(TARGET tst_hardware_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_hardware_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_hardware_page"
)

add_test(
    NAME tst_hardware_page
    COMMAND tst_hardware_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_hardware_page.qml"
)

add_executable(test_sensor_bridge_provider
    unit/test_sensor_bridge_provider.cpp
)

target_include_directories(test_sensor_bridge_provider
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_sensor_bridge_provider
    PRIVATE
        lcc::platform_win32
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_sensor_bridge_provider)

gtest_discover_tests(test_sensor_bridge_provider)

add_executable(test_process_guard
    unit/test_process_guard.cpp
)

target_include_directories(test_process_guard
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_process_guard
    PRIVATE
        lcc::platform_win32
        lcc::processes
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_process_guard)

gtest_discover_tests(test_process_guard)

add_executable(test_process_model
    unit/test_process_model.cpp
)

target_include_directories(test_process_model
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_process_model
    PRIVATE
        lcc::app_lib
        lcc::processes
        lcc::core
        Qt6::Core
        Qt6::Test
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_process_model)

add_custom_command(TARGET test_process_model POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_process_model>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_process_model"
)

gtest_discover_tests(test_process_model)

add_executable(tst_processes_page
    qml/tst_processes_page.cpp
)

set_target_properties(tst_processes_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_processes_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_processes_page
    PRIVATE
        lcc::app_lib
        lcc::processes
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_processes_page)

add_custom_command(TARGET tst_processes_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_processes_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_processes_page"
)

add_test(
    NAME tst_processes_page
    COMMAND tst_processes_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_processes_page.qml"
)

add_executable(test_startup_service
    unit/test_startup_service.cpp
)

target_include_directories(test_startup_service
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_startup_service
    PRIVATE
        lcc::platform_win32
        lcc::optimizer
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_startup_service)

gtest_discover_tests(test_startup_service)

add_executable(tst_startup_tab
    qml/tst_startup_tab.cpp
)

set_target_properties(tst_startup_tab PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_startup_tab
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_startup_tab
    PRIVATE
        lcc::app_lib
        lcc::optimizer
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_startup_tab)

add_custom_command(TARGET tst_startup_tab POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_startup_tab>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_startup_tab"
)

add_test(
    NAME tst_startup_tab
    COMMAND tst_startup_tab -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_startup_tab.qml"
)

add_executable(test_cleaner_policy
    unit/test_cleaner_policy.cpp
)

target_include_directories(test_cleaner_policy
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_cleaner_policy
    PRIVATE
        lcc::platform_win32
        lcc::optimizer
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_cleaner_policy)

gtest_discover_tests(test_cleaner_policy)

add_executable(test_storage_scanner
    unit/test_storage_scanner.cpp
)

target_include_directories(test_storage_scanner
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_storage_scanner
    PRIVATE
        lcc::platform_win32
        lcc::optimizer
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_storage_scanner)

gtest_discover_tests(test_storage_scanner)

add_executable(test_optimizer_settings
    unit/test_optimizer_settings.cpp
)

target_include_directories(test_optimizer_settings
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_optimizer_settings
    PRIVATE
        lcc::platform_win32
        lcc::optimizer
        lcc::helper_lib
        lcc::ipc
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_optimizer_settings)

gtest_discover_tests(test_optimizer_settings)

add_executable(tst_optimizer_page
    qml/tst_optimizer_page.cpp
)

set_target_properties(tst_optimizer_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_optimizer_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_optimizer_page
    PRIVATE
        lcc::app_lib
        lcc::optimizer
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_optimizer_page)

add_custom_command(TARGET tst_optimizer_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_optimizer_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_optimizer_page"
)

add_test(
    NAME tst_optimizer_page
    COMMAND tst_optimizer_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_optimizer_page.qml"
)

add_executable(test_launcher_ranker
    unit/test_launcher_ranker.cpp
)

target_include_directories(test_launcher_ranker
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_launcher_ranker
    PRIVATE
        lcc::platform_win32
        lcc::launcher
        lcc::core
        Qt6::Core
        Qt6::Gui
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_launcher_ranker)

add_custom_command(TARGET test_launcher_ranker POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        "$<TARGET_FILE:test_launcher_ranker>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs for test_launcher_ranker"
)

gtest_discover_tests(test_launcher_ranker)

add_executable(tst_launcher_window
    qml/tst_launcher_window.cpp
)

set_target_properties(tst_launcher_window PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_launcher_window
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_launcher_window
    PRIVATE
        lcc::app_lib
        lcc::launcher
        lcc::platform_win32
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        lcc::ui_shell
        lcc_ui_shellplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::Test
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_launcher_window)

add_custom_command(TARGET tst_launcher_window POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_launcher_window>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_launcher_window"
)

add_test(
    NAME tst_launcher_window
    COMMAND tst_launcher_window -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_launcher_window.qml"
)

add_executable(test_automation_engine
    unit/test_automation_engine.cpp
)

target_include_directories(test_automation_engine
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_automation_engine
    PRIVATE
        lcc::platform_win32
        lcc::automation
        lcc::processes
        lcc::launcher
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_automation_engine)

gtest_discover_tests(test_automation_engine)

add_executable(test_powershell_runner
    integration/test_powershell_runner.cpp
)

target_include_directories(test_powershell_runner
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_powershell_runner
    PRIVATE
        lcc::platform_win32
        lcc::automation
        lcc::core
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_powershell_runner)

gtest_discover_tests(test_powershell_runner)

add_executable(tst_automation_page
    qml/tst_automation_page.cpp
)

set_target_properties(tst_automation_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_automation_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_automation_page
    PRIVATE
        lcc::app_lib
        lcc::automation
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_automation_page)

add_custom_command(TARGET tst_automation_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_automation_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_automation_page"
)

add_test(
    NAME tst_automation_page
    COMMAND tst_automation_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_automation_page.qml"
)

find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_executable(test_game_lifecycle
    unit/test_game_lifecycle.cpp
)

target_include_directories(test_game_lifecycle
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_game_lifecycle
    PRIVATE
        lcc::platform_win32
        lcc::gaming
        lcc::automation
        lcc::processes
        lcc::core
        unofficial::sqlite3::sqlite3
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_game_lifecycle)

gtest_discover_tests(test_game_lifecycle)

add_executable(test_game_sessions
    unit/test_game_sessions.cpp
)

target_include_directories(test_game_sessions
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(test_game_sessions
    PRIVATE
        lcc::platform_win32
        lcc::gaming
        lcc::automation
        lcc::processes
        lcc::core
        unofficial::sqlite3::sqlite3
        GTest::gtest
        GTest::gmock
)

lcc_apply_compiler_options(test_game_sessions)

gtest_discover_tests(test_game_sessions)

add_executable(tst_gaming_page
    qml/tst_gaming_page.cpp
)

set_target_properties(tst_gaming_page PROPERTIES
    AUTOMOC ON
)

target_include_directories(tst_gaming_page
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(tst_gaming_page
    PRIVATE
        lcc::app_lib
        lcc::gaming
        lcc::automation
        lcc::platform_win32
        lcc::core
        lcc::ui_design_system
        lcc_ui_design_systemplugin
        lcc::ui_components
        lcc_ui_componentsplugin
        lcc::ui_charts
        lcc_ui_chartsplugin
        lcc::ui_pages
        lcc_ui_pagesplugin
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Svg
        Qt6::QuickTest
)

lcc_apply_compiler_options(tst_gaming_page)

add_custom_command(TARGET tst_gaming_page POST_BUILD
    COMMAND "${LCC_WINDEPLOYQT_EXECUTABLE}"
        $<IF:$<CONFIG:Debug>,--debug,--release>
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        --qmldir "${CMAKE_SOURCE_DIR}/src/ui/qml"
        --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
        "$<TARGET_FILE:tst_gaming_page>"
    COMMENT "Deploying Qt 6.12.1 runtime DLLs and QML imports for tst_gaming_page"
)

add_test(
    NAME tst_gaming_page
    COMMAND tst_gaming_page -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_gaming_page.qml"
)
