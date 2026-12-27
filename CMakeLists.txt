cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(Wacove VERSION 1.2.2 LANGUAGES CXX)

option(WACOVE_UIACCESS "Enable uiAccess=true in application manifest" OFF)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

if(WACOVE_UIACCESS)
    set(WACOVE_UIACCESS_VALUE "true")
else()
    set(WACOVE_UIACCESS_VALUE "false")
endif()

set(GENERATED_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/Wacove.manifest")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest.in"
    "${GENERATED_MANIFEST}"
    @ONLY
)

set(YLAND_SOURCES
    src/main.cpp
    src/App.cpp
    src/Config.cpp
    src/CrashHandler.cpp
    src/DrawerService.cpp
    src/DropIngestor.cpp
    src/Log.cpp
    src/LyricsService.cpp
    src/MediaService.cpp
    src/NotificationService.cpp
    src/ReminderService.cpp
    src/TimerService.cpp
    src/NotchShape.cpp
    src/NotchWindow.cpp
    src/Renderer.cpp
    src/SystemHudService.cpp
    src/TrayIcon.cpp
    src/WeatherService.cpp
    src/ZOrderGuard.cpp
    src/ui/PageTabs.cpp
    src/ui/LyricsRenderer.cpp
    src/ui/MediaPage.cpp
    src/ui/ClockPage.cpp
    src/ui/DrawerPage.cpp
    src/ui/RemindersPage.cpp
    src/ui/SettingsWindow.cpp
    src/ui/CollapsedActivity.cpp
    src/ui/HudOverlay.cpp
    src/ui/NotificationBanner.cpp
    res/app.rc
)

add_executable(Wacove WIN32 ${YLAND_SOURCES})

if(WACOVE_UIACCESS)
    target_compile_definitions(Wacove PRIVATE WACOVE_UIACCESS_BUILD=1)
endif()

target_include_directories(Wacove PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(Wacove PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_compile_options(Wacove PRIVATE
    /std:c++20
    /EHsc
    /permissive-
    /utf-8
    /W4
    /O2
    /Gy
    /GL
)

target_link_options(Wacove PRIVATE
    /LTCG
    /OPT:REF
    /OPT:ICF
    /SUBSYSTEM:WINDOWS
    /MANIFEST:EMBED
    /MANIFESTUAC:NO
    "/MANIFESTINPUT:${GENERATED_MANIFEST}"
)

target_link_libraries(Wacove PRIVATE
    d2d1
    dwrite
    dwmapi
    windowscodecs
    shcore
    windowsapp
    dbghelp
    shlwapi
    ole32
    oleaut32
    wbemuuid
    shell32
    advapi32
    user32
    gdi32
    winhttp
    crypt32
    imm32
    setupapi
    version
)

set(WACOVE_UIACCESS_VALUE "false")
set(HELPER_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/WacoveDropHelper.manifest")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest.in"
    "${HELPER_MANIFEST}"
    @ONLY
)

add_executable(WacoveDropHelper WIN32
    src/DropHelperMain.cpp
    src/DropIngestor.cpp
    src/Config.cpp
    src/Log.cpp
    res/app.rc
)

target_include_directories(WacoveDropHelper PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(WacoveDropHelper PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_compile_options(WacoveDropHelper PRIVATE
    /std:c++20
    /EHsc
    /permissive-
    /utf-8
    /W4
    /O2
    /Gy
    /GL
)

target_link_options(WacoveDropHelper PRIVATE
    /LTCG
    /OPT:REF
    /OPT:ICF
    /SUBSYSTEM:WINDOWS
    /MANIFEST:EMBED
    /MANIFESTUAC:NO
    "/MANIFESTINPUT:${HELPER_MANIFEST}"
)

target_link_libraries(WacoveDropHelper PRIVATE
    ole32
    oleaut32
    shell32
    shlwapi
    shcore
    windowscodecs
    winhttp
    crypt32
    advapi32
    user32
    gdi32
    imm32
)
