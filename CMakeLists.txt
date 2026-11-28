cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)

set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
set(CMAKE_CXX_FLAGS_INIT "/utf-8")

project(LiteDock VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "LiteDock requires MSVC (Visual Studio 2022 Build Tools).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT for single-file zero-dependency executable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(LITEDOCK_SOURCES
    src/main.cpp
    src/core/Log.cpp
    src/core/Config.cpp
    src/core/Prefetch.cpp
    src/core/LunarCalendar.cpp
    src/render/GraphicsDevice.cpp
    src/render/CompositionHost.cpp
    src/render/FrostedGlass.cpp
    src/render/MacIcons.cpp
    src/ui/MacMenuWindow.cpp
    src/shell/TaskbarManager.cpp
    src/shell/AppLauncher.cpp
    src/shell/AppCatalog.cpp
    src/shell/SystemStatus.cpp
    src/shell/TrayMonitor.cpp
    src/shell/NotificationMonitor.cpp
    src/shell/WindowTracker.cpp
    src/shell/IconLoader.cpp
    src/shell/StartupTask.cpp
    src/shell/DropTarget.cpp
    src/shell/PowerActions.cpp
    src/dock/DockModel.cpp
    src/dock/DockLayout.cpp
    src/dock/AllAppsWindow.cpp
    src/dock/SettingsDialog.cpp
    src/dock/NotificationCenterWindow.cpp
    src/dock/TopBarPopover.cpp
    src/dock/TopBarWindow.cpp
    src/dock/DockWindow.cpp
    src/core/Log.h
    src/core/Config.h
    src/core/Prefetch.h
    src/core/LunarCalendar.h
    src/core/Spring.h
    src/render/GraphicsDevice.h
    src/render/CompositionHost.h
    src/render/FrostedGlass.h
    src/render/MacIcons.h
    src/ui/MacMenuWindow.h
    src/shell/TaskbarManager.h
    src/shell/AppLauncher.h
    src/shell/AppCatalog.h
    src/shell/SystemStatus.h
    src/shell/TrayMonitor.h
    src/shell/NotificationMonitor.h
    src/shell/WindowTracker.h
    src/shell/IconLoader.h
    src/shell/StartupTask.h
    src/shell/DropTarget.h
    src/shell/PowerActions.h
    src/dock/DockModel.h
    src/dock/DockLayout.h
    src/dock/AllAppsWindow.h
    src/dock/SettingsDialog.h
    src/dock/NotificationCenterWindow.h
    src/dock/TopBarPopover.h
    src/dock/TopBarWindow.h
    src/dock/DockWindow.h
)

add_executable(LiteDock WIN32
    ${LITEDOCK_SOURCES}
    res/LiteDock.rc
    res/app.manifest
)

target_include_directories(LiteDock PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/res)
target_precompile_headers(LiteDock PRIVATE ${CMAKE_SOURCE_DIR}/src/pch.h)

target_compile_definitions(LiteDock PRIVATE
    UNICODE _UNICODE NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000B)

target_compile_options(LiteDock PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /utf-8 /EHsc /wd4100>
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:/O2 /GL /Gw /Gy>)

target_link_options(LiteDock PRIVATE
    $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    "/MAP:$<TARGET_FILE_DIR:LiteDock>/LiteDock.map"
    /DELAYLOAD:d3d11.dll
    /DELAYLOAD:d2d1.dll
    /DELAYLOAD:dwrite.dll
    /DELAYLOAD:dwmapi.dll
    /DELAYLOAD:windowscodecs.dll
    /DELAYLOAD:CoreMessaging.dll
    /DELAYLOAD:wlanapi.dll
    /DELAYLOAD:dxva2.dll
    /DELAYLOAD:version.dll)

target_link_libraries(LiteDock PRIVATE
    d3d11 dxgi dxguid d2d1 dwrite dwmapi shcore shlwapi shell32
    ole32 oleaut32 uuid user32 gdi32 advapi32 windowscodecs propsys
    comctl32 imm32 powrprof wlanapi bthprops dxva2 iphlpapi ws2_32
    CoreMessaging windowsapp delayimp version taskschd)

enable_testing()
add_executable(DockTests
    tests/DockTests.cpp
    src/shell/StartupTask.cpp
    src/core/Config.cpp
    src/core/Log.cpp
    src/core/LunarCalendar.cpp
    src/dock/DockModel.cpp
    src/dock/DockLayout.cpp
    src/render/MacIcons.cpp
    src/shell/AppCatalog.cpp
    src/shell/AppLauncher.cpp
    src/shell/SystemStatus.cpp
    src/shell/TrayMonitor.cpp
    src/shell/NotificationMonitor.cpp
)
target_include_directories(DockTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_precompile_headers(DockTests PRIVATE ${CMAKE_SOURCE_DIR}/src/pch.h)
target_compile_definitions(DockTests PRIVATE
    UNICODE _UNICODE NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000B)
target_compile_options(DockTests PRIVATE /W4 /permissive- /utf-8 /EHsc /wd4100)
target_link_libraries(DockTests PRIVATE
    d2d1 dwmapi powrprof user32 shell32 shlwapi advapi32 ole32 oleaut32 uuid propsys
    imm32 wlanapi bthprops dxva2 iphlpapi ws2_32 windowsapp version taskschd)
add_test(NAME DockTests COMMAND DockTests)
