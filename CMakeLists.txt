cmake_minimum_required(VERSION 3.28)

project(LegionControlCenter
    VERSION 0.1.0
    DESCRIPTION "Legion Control Center — Windows 11 system monitoring, optimization, automation, and gaming utility"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LCC_BUILD_TESTS "Build Legion Control Center unit and integration tests" ON)
option(LCC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors (/WX)" OFF)
option(LCC_VERIFY_QT6 "Verify Qt 6.12.1 components via find_package during configure" ON)

include(CTest)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/CompilerOptions.cmake")

if(LCC_VERIFY_QT6)
    find_package(Qt6 REQUIRED COMPONENTS
        Core
        Gui
        Qml
        Quick
        QuickControls2
        QuickLayouts
        Svg
        Concurrent
        Test
        QuickTest
    )
    message(STATUS "Verified Qt6 version: ${Qt6_VERSION} at ${Qt6_DIR}")
endif()

add_subdirectory(src/core)
add_subdirectory(src/platform/win32)
add_subdirectory(src/ui)
add_subdirectory(src/app)

if(LCC_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests)
endif()
