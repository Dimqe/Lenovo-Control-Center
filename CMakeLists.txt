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
option(LCC_ALLOW_UNSIGNED_IPC_DEV "Allow unsigned IPC peers in Debug builds only (FORBIDDEN in Release)" OFF)
set(LCC_RELEASE_CERT_SHA256 "" CACHE STRING "Pinned 64-hex SHA-256 Authenticode certificate thumbprint for Release IPC")

if(LCC_ALLOW_UNSIGNED_IPC_DEV)
    string(TOLOWER "${CMAKE_BUILD_TYPE}" _lcc_build_type_lower)
    if(NOT _lcc_build_type_lower STREQUAL "debug")
        message(FATAL_ERROR
            "LCC_ALLOW_UNSIGNED_IPC_DEV=ON is strictly forbidden in non-Debug builds "
            "(CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}'). Release and CI builds must enforce WinVerifyTrust.")
    endif()
endif()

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
add_subdirectory(src/ipc)
add_subdirectory(src/modules/hardware)
add_subdirectory(src/modules/processes)
add_subdirectory(src/modules/optimizer)
add_subdirectory(src/modules/launcher)
add_subdirectory(src/modules/automation)
add_subdirectory(src/modules/gaming)
add_subdirectory(src/platform/win32)
add_subdirectory(src/modules/dashboard)
add_subdirectory(src/ui)
add_subdirectory(src/app)
add_subdirectory(src/helper)

if(LCC_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests)
endif()
