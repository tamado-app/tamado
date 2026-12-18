cmake_minimum_required(VERSION 3.24)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<CONFIG:Debug>,Embedded,>")
endif()
project(Tamado VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

add_library(tamado_core STATIC
    src/ai/MiniJson.h
    src/ai/MiniJson.cpp
    src/ai/AiQuotaTypes.h
    src/ai/AiQuotaLogic.h
    src/ai/AiQuotaLogic.cpp
    src/ai/AiCliSetup.h
    src/ai/AiCliSetup.cpp
    src/ai/SecretStore.h
    src/ai/SecretStore.cpp
    src/app/AppInfo.h
    src/app/AppConfig.h
    src/app/ConfigStore.h
    src/app/ConfigStore.cpp
    src/app/QuickActions.h
    src/app/QuickActions.cpp
    src/app/UpdateLogic.h
    src/app/UpdateLogic.cpp
    src/audio/FocusTimer.h
    src/audio/FocusTimer.cpp
    src/battery/BatteryTypes.h
    src/battery/BatteryRegistry.h
    src/battery/BatteryRegistry.cpp
    src/battery/BatteryForecast.h
    src/battery/BatteryForecast.cpp
    src/battery/HidppProtocol.h
    src/battery/HidppProtocol.cpp
    src/taskbar/TaskbarLayout.h
    src/taskbar/TaskbarLayout.cpp
    src/sensors/SensorFormat.h
    src/sensors/SensorFormat.cpp
)

target_include_directories(tamado_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(tamado_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(tamado_core PUBLIC
    advapi32
    bcrypt
    crypt32
    shell32
)

if(MSVC)
    target_compile_options(tamado_core PUBLIC /W4 /utf-8 /permissive- /EHsc)
endif()

add_executable(Tamado WIN32
    src/main.cpp
    src/app/AppCli.h
    src/app/AppCli.cpp
    src/app/AppController.h
    src/app/AppController.cpp
    src/app/UpdateClient.h
    src/app/UpdateClient.cpp
    src/app/WinTheme.h
    src/app/WinTheme.cpp
    src/app/MemoryStats.h
    src/app/MemoryStats.cpp
    src/taskbar/TaskbarTracker.h
    src/taskbar/TaskbarTracker.cpp
    src/sensors/SystemSensors.h
    src/sensors/SystemSensors.cpp
    src/audio/PolicyConfigTest.h
    src/audio/PolicyConfigTest.cpp
    src/audio/AudioController.h
    src/audio/AudioController.cpp
    src/audio/CameraController.h
    src/audio/CameraController.cpp
    src/audio/MediaController.h
    src/audio/MediaController.cpp
    src/audio/KeepAwake.h
    src/audio/KeepAwake.cpp
    src/audio/RadioController.h
    src/audio/RadioController.cpp
    src/battery/BluetoothClassicAdapter.h
    src/battery/BluetoothClassicAdapter.cpp
    src/battery/BluetoothLeAdapter.h
    src/battery/BluetoothLeAdapter.cpp
    src/battery/LogitechHidppAdapter.h
    src/battery/LogitechHidppAdapter.cpp
    src/battery/BatteryManager.h
    src/battery/BatteryManager.cpp
    src/ai/IAiQuotaProvider.h
    src/ai/HttpClient.h
    src/ai/HttpClient.cpp
    src/ai/SubprocessRunner.h
    src/ai/SubprocessRunner.cpp
    src/ai/AiQuotaManager.h
    src/ai/AiQuotaManager.cpp
    src/ai/providers/CodexProvider.h
    src/ai/providers/CodexProvider.cpp
    src/ai/providers/OpenCodeProvider.h
    src/ai/providers/OpenCodeProvider.cpp
    src/ai/providers/AntigravityProvider.h
    src/ai/providers/AntigravityProvider.cpp
    src/ui/GdiCanvas.h
    src/ui/GdiCanvas.cpp
    src/ui/DesignTokens.h
    src/ui/UiFonts.h
    src/ui/UiFonts.cpp
    src/ui/VectorIconData.h
    src/ui/VectorIcons.h
    src/ui/VectorIcons.cpp
    src/ui/SoftD2DCanvas.h
    src/ui/SoftD2DCanvas.cpp
    src/ui/D2DSurface.h
    src/ui/D2DSurface.cpp
    src/ui/TooltipWindow.h
    src/ui/TooltipWindow.cpp
    src/ui/PopoverWindow.h
    src/ui/PopoverWindow.cpp
    src/ui/FocusToastWindow.h
    src/ui/FocusToastWindow.cpp
    src/ui/CapsuleWindow.h
    src/ui/CapsuleWindow.cpp
    src/ui/PopupWindow.h
    src/ui/PopupWindow.cpp
    src/ui/SettingsWindow.h
    src/ui/SettingsWindow.cpp
    src/ui/TrayIcon.h
    src/ui/TrayIcon.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
)

target_link_libraries(Tamado PRIVATE
    tamado_core
    user32
    gdi32
    msimg32
    dwmapi
    uxtheme
    comctl32
    comdlg32
    ole32
    oleaut32
    uiautomationcore
    shell32
    psapi
    advapi32
    iphlpapi
    pdh
    cfgmgr32
    setupapi
    hid
    bthprops
    winhttp
    runtimeobject
    uuid
    delayimp
    d3d11
    dxgi
    d2d1
    dwrite
    dcomp
    windowscodecs
    powrprof
    wbemuuid
)

if(MSVC)
    target_compile_options(Tamado PRIVATE /bigobj)
    target_link_options(Tamado PRIVATE
        /DELAYLOAD:d3d11.dll
        /DELAYLOAD:dxgi.dll
        /DELAYLOAD:d2d1.dll
        /DELAYLOAD:dwrite.dll
        /DELAYLOAD:dcomp.dll
        /MANIFEST:EMBED
        $<$<CONFIG:Release>:/DEBUG:NONE>
    )
endif()

# Native user-level installer (embeds Tamado.exe as RCDATA resource, zero UAC)
set(TAMADO_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/Tamado.ico")
set(TAMADO_PAYLOAD_PATH "${CMAKE_CURRENT_BINARY_DIR}/Tamado.exe")
set(TAMADO_SETUP_RC "${CMAKE_CURRENT_BINARY_DIR}/TamadoSetup.rc")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/installer/TamadoSetup.rc.in"
    "${TAMADO_SETUP_RC}"
    @ONLY
)
set_source_files_properties("${TAMADO_SETUP_RC}" PROPERTIES
    OBJECT_DEPENDS "${TAMADO_PAYLOAD_PATH};${TAMADO_ICON_PATH}"
)

add_executable(TamadoSetup WIN32
    src/installer/TamadoSetup.cpp
    "${TAMADO_SETUP_RC}"
    src/installer/TamadoSetup.manifest
)
add_dependencies(TamadoSetup Tamado)
target_include_directories(TamadoSetup PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(TamadoSetup PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(TamadoSetup PRIVATE
    user32
    gdi32
    gdiplus
    comctl32
    dwmapi
    uxtheme
    ole32
    shell32
    advapi32
    uuid
)
if(MSVC)
    target_compile_options(TamadoSetup PRIVATE /W4 /utf-8 /permissive- /EHsc)
    target_link_options(TamadoSetup PRIVATE
        /MANIFEST:EMBED
        $<$<CONFIG:Release>:/DEBUG:NONE>
    )
endif()

add_executable(Tamado_Tests
    tests/TaskbarLayoutTests.cpp
)
target_link_libraries(Tamado_Tests PRIVATE tamado_core)
add_test(NAME TaskbarLayoutTests COMMAND Tamado_Tests)

add_executable(Tamado_Stage2Tests
    tests/Stage2CoreTests.cpp
)
target_link_libraries(Tamado_Stage2Tests PRIVATE tamado_core)
add_test(NAME Stage2CoreTests COMMAND Tamado_Stage2Tests)

add_executable(Tamado_Stage3Tests
    tests/Stage3BatteryTests.cpp
)
target_link_libraries(Tamado_Stage3Tests PRIVATE tamado_core)
add_test(NAME Stage3BatteryTests COMMAND Tamado_Stage3Tests)

add_executable(Tamado_Stage4Tests
    tests/Stage4AiQuotaTests.cpp
    src/ai/SubprocessRunner.cpp
)
target_link_libraries(Tamado_Stage4Tests PRIVATE tamado_core)
add_test(NAME Stage4AiQuotaTests COMMAND Tamado_Stage4Tests)

add_executable(Tamado_Stage5Tests
    tests/Stage5SettingsTests.cpp
    src/app/WinTheme.cpp
    src/ui/UiFonts.cpp
    src/ui/VectorIcons.cpp
    src/ui/TooltipWindow.cpp
    src/ui/PopoverWindow.cpp
    src/ui/CapsuleWindow.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
    src/ui/PopupWindow.cpp
    src/ui/SoftD2DCanvas.cpp
    src/ui/D2DSurface.cpp
)
target_link_libraries(Tamado_Stage5Tests PRIVATE
    tamado_core user32 gdi32 msimg32 dwmapi d2d1 dwrite d3d11 dxgi dcomp comctl32 windowscodecs powrprof wbemuuid ole32 oleaut32
)
add_test(NAME Stage5SettingsTests COMMAND Tamado_Stage5Tests)

add_executable(Tamado_Stage6Tests
    tests/Stage6UiTests.cpp
    src/ai/HttpClient.cpp
    src/app/UpdateClient.cpp
    src/app/WinTheme.cpp
    src/ui/UiFonts.cpp
    src/ui/VectorIcons.cpp
    src/ui/TooltipWindow.cpp
    src/ui/PopoverWindow.cpp
    src/ui/FocusToastWindow.cpp
    src/ui/CapsuleWindow.cpp
    src/ui/SettingsWindow.cpp
    src/ui/PopupWindow.cpp
    src/ui/SoftD2DCanvas.cpp
    src/ui/D2DSurface.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
)
target_link_libraries(Tamado_Stage6Tests PRIVATE
    tamado_core user32 gdi32 msimg32 comctl32 comdlg32 uxtheme ole32 oleaut32 dwmapi d2d1 dwrite d3d11 dxgi dcomp gdiplus windowscodecs powrprof wbemuuid winhttp
)
add_test(NAME Stage6UiTests COMMAND Tamado_Stage6Tests)
