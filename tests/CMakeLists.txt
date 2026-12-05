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
