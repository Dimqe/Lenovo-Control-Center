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
