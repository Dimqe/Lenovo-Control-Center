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

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Test)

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
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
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
