find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick)
find_package(nlohmann_json CONFIG REQUIRED)

add_library(lcc_platform_win32 STATIC
    DwmTitlebar.hpp
    DwmTitlebar.cpp
    SingleInstanceGuard.hpp
    SingleInstanceGuard.cpp
    WinApiTelemetryProvider.hpp
    WinApiTelemetryProvider.cpp
    NvmlGpuProvider.hpp
    NvmlGpuProvider.cpp
    SmbiosReader.hpp
    SmbiosReader.cpp
    CpuTopologyReader.hpp
    CpuTopologyReader.cpp
    StorageInfoProvider.hpp
    StorageInfoProvider.cpp
    LenovoWmiReader.hpp
    LenovoWmiReader.cpp
    SensorBridgeProvider.hpp
    SensorBridgeProvider.cpp
    TrustVerifierCache.hpp
    TrustVerifierCache.cpp
    ProcessWin32Adapter.hpp
    ProcessWin32Adapter.cpp
    StartupWin32Adapter.hpp
    StartupWin32Adapter.cpp
    StorageScannerWin32.hpp
    StorageScannerWin32.cpp
    TempCleanerWin32.hpp
    TempCleanerWin32.cpp
    WindowsSettingsAdapter.hpp
    WindowsSettingsAdapter.cpp
    AppxAdapter.hpp
    AppxAdapter.cpp
    HotkeyWin32.hpp
    HotkeyWin32.cpp
    ShellIconCache.hpp
    ShellIconCache.cpp
    InstalledAppsProvider.hpp
    InstalledAppsProvider.cpp
    WindowsSearchProvider.hpp
    WindowsSearchProvider.cpp
    PowerPlanWin32.hpp
    PowerPlanWin32.cpp
    WasapiAudioWin32.hpp
    WasapiAudioWin32.cpp
    MacroSenderWin32.hpp
    MacroSenderWin32.cpp
    PowerShellJobRunner.hpp
    PowerShellJobRunner.cpp
    HudOverlayWindow.hpp
    HudOverlayWindow.cpp
    PresentMonWin32Adapter.hpp
    PresentMonWin32Adapter.cpp
)

add_library(lcc::platform_win32 ALIAS lcc_platform_win32)

set_target_properties(lcc_platform_win32 PROPERTIES
    AUTOMOC ON
)

target_include_directories(lcc_platform_win32
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(lcc_platform_win32
    PUBLIC
        lcc::core
        lcc::hardware
        lcc::processes
        lcc::optimizer
        lcc::launcher
        lcc::automation
        lcc::gaming
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
    PRIVATE
        nlohmann_json::nlohmann_json
        advapi32
        crypt32
        dwmapi
        dxgi
        gdi32
        ole32
        oleaut32
        pdh
        powrprof
        taskschd
        user32
        shell32
        wintrust
        runtimeobject
)

lcc_apply_compiler_options(lcc_platform_win32)
