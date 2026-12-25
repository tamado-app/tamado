cmake_minimum_required(VERSION 3.24)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    # /Z7 puts debug records into .obj (safe for parallel Ninja builds) so Release Tamado can link
    # a separate Tamado.pdb without shipping paths inside Tamado.exe.
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
endif()
project(Tamado VERSION 1.3.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TAMADO_ENABLE_HW_REPORT "Enable opt-in anonymous hardware compatibility report" ON)
set(TAMADO_HW_COLLECTOR_URL "https://tamado-hw-collector.tamado-app.workers.dev" CACHE STRING "Base URL of tamado-hw-collector")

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
    src/app/CrashHandler.h
    src/app/CrashHandler.cpp
    src/app/HotkeyManager.h
    src/app/HotkeyManager.cpp
    src/app/I18n.h
    src/app/I18n.cpp
    src/app/QuickActions.h
    src/app/QuickActions.cpp
    src/app/SystemPaths.h
    src/app/InstallLogic.h
    src/app/InstallLogic.cpp
    src/app/UpdateLogic.h
    src/app/UpdateLogic.cpp
    src/app/NotificationPolicy.h
    src/app/NotificationPolicy.cpp
    src/app/NotificationManager.h
    src/app/NotificationManager.cpp
    src/audio/AudioNaming.h
    src/audio/AudioNaming.cpp
    src/audio/FocusTimer.h
    src/audio/FocusTimer.cpp
    src/battery/BatteryTypes.h
    src/battery/BatteryRegistry.h
    src/battery/BatteryRegistry.cpp
    src/battery/BatteryForecast.h
    src/battery/BatteryForecast.cpp
    src/battery/HidppProtocol.h
    src/battery/HidppProtocol.cpp
    src/battery/wireless/HidCollection.h
    src/battery/wireless/WirelessProtocols.h
    src/battery/wireless/WirelessProtocols.cpp
    src/battery/wireless/WirelessProtocolsWave2.h
    src/battery/wireless/WirelessProtocolsWave2.cpp
    src/battery/AppleProximity.h
    src/battery/AppleProximity.cpp
    src/battery/TwsProtocols.h
    src/battery/TwsProtocols.cpp
    src/battery/wireless/DeviceProfiles.h
    src/battery/wireless/DeviceProfiles.cpp
    src/battery/wireless/BatterySanitizer.h
    src/battery/wireless/BatterySanitizer.cpp
    src/diag/DiagSanitize.h
    src/diag/DiagSanitize.cpp
    src/diag/EventLog.h
    src/diag/EventLog.cpp
    src/diag/HwReport.h
    src/diag/HwReport.cpp
    src/taskbar/TaskbarLayout.h
    src/taskbar/TaskbarLayout.cpp
    src/sensors/CpuTempSources.h
    src/sensors/CpuTempSources.cpp
    src/sensors/SensorFormat.h
    src/sensors/SensorFormat.cpp
    src/sensors/SensorMath.h
    src/sensors/SensorMath.cpp
    src/app/SystemActivity.h
    src/app/SystemActivity.cpp
)

target_include_directories(tamado_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(tamado_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    TAMADO_ENABLE_HW_REPORT=$<BOOL:${TAMADO_ENABLE_HW_REPORT}>
    TAMADO_HW_COLLECTOR_URL_LITERAL="${TAMADO_HW_COLLECTOR_URL}"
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

# Windows and drawing, compiled once for Tamado.exe and the UI tests.
add_library(tamado_ui STATIC
    src/app/WinTheme.h
    src/app/WinTheme.cpp
    src/ui/UiFonts.h
    src/ui/UiFonts.cpp
    src/ui/VectorIcons.h
    src/ui/VectorIcons.cpp
    src/ui/TooltipWindow.h
    src/ui/TooltipWindow.cpp
    src/ui/PopoverWindow.h
    src/ui/PopoverWindow.cpp
    src/ui/ToastWindow.h
    src/ui/ToastWindow.cpp
    src/ui/FocusToastWindow.h
    src/ui/FocusToastWindow.cpp
    src/ui/CapsuleWindow.h
    src/ui/CapsuleWindow.cpp
    src/ui/SettingsWindow.h
    src/ui/SettingsWindow.cpp
    src/ui/PopupWindow.h
    src/ui/PopupWindow.cpp
    src/ui/SoftD2DCanvas.h
    src/ui/SoftD2DCanvas.cpp
    src/ui/D2DSurface.h
    src/ui/D2DSurface.cpp
)
target_link_libraries(tamado_ui PUBLIC tamado_core)

add_executable(Tamado WIN32
    src/main.cpp
    src/app/AppCli.h
    src/app/AppCli.cpp
    src/app/AppController.h
    src/app/AppController.cpp
    src/app/UpdateClient.h
    src/app/UpdateClient.cpp
    src/app/WinrtAwait.h
    src/app/MemoryStats.h
    src/app/MemoryStats.cpp
    src/taskbar/TaskbarTracker.h
    src/taskbar/TaskbarTracker.cpp
    src/sensors/CpuTempMonitor.h
    src/sensors/CpuTempMonitor.cpp
    src/sensors/SystemSensors.h
    src/sensors/SystemSensors.cpp
    src/sensors/GpuVendorTemp.h
    src/sensors/GpuVendorTemp.cpp
    src/sensors/vendor/AdlxMinimal.h
    src/sensors/vendor/LevelZeroMinimal.h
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
    src/battery/GamepadAdapter.h
    src/battery/GamepadAdapter.cpp
    src/battery/wireless/HidAccess.h
    src/battery/wireless/HidAccess.cpp
    src/battery/wireless/WirelessHidAdapter.h
    src/battery/wireless/WirelessHidAdapter.cpp
    src/battery/wireless/WirelessHidWave2.h
    src/battery/wireless/WirelessHidWave2.cpp
    src/battery/AppleBleAdapter.h
    src/battery/AppleBleAdapter.cpp
    src/battery/TwsRfcommAdapter.h
    src/battery/TwsRfcommAdapter.cpp
    src/battery/BatteryManager.h
    src/battery/BatteryManager.cpp
    src/diag/DiagnosticsExport.h
    src/diag/DiagnosticsExport.cpp
    src/diag/HwReportClient.h
    src/diag/HwReportClient.cpp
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
    src/ui/VectorIconData.h
    src/ui/TrayIcon.h
    src/ui/TrayIcon.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
)

target_link_libraries(Tamado PRIVATE
    tamado_ui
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
    ws2_32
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
    xinput
    wtsapi32
)

if(MSVC)
    target_compile_options(Tamado PRIVATE /bigobj)
    target_link_options(Tamado PRIVATE
        /DELAYLOAD:xinput1_4.dll
        /DELAYLOAD:d3d11.dll
        /DELAYLOAD:dxgi.dll
        /DELAYLOAD:d2d1.dll
        /DELAYLOAD:dwrite.dll
        /DELAYLOAD:dcomp.dll
        /DEPENDENTLOADFLAG:0x800  # imported DLLs only from System32, never from the program folder
        /MANIFEST:EMBED
        $<$<CONFIG:Release>:/DEBUG:FULL>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/PDBALTPATH:Tamado.pdb>
    )
endif()

# Native user-level installer (embeds Tamado.exe as RCDATA resource, zero UAC)
set(TAMADO_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/Tamado.ico")
set(TAMADO_PAYLOAD_PATH "${CMAKE_CURRENT_BINARY_DIR}/Tamado.exe")
set(TAMADO_SETUP_LOCALE_RU "${CMAKE_CURRENT_SOURCE_DIR}/src/installer/locales/setup-ru.json")
set(TAMADO_SETUP_LOCALE_EN "${CMAKE_CURRENT_SOURCE_DIR}/src/installer/locales/setup-en.json")
set(TAMADO_SETUP_RC "${CMAKE_CURRENT_BINARY_DIR}/TamadoSetup.rc")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/installer/TamadoSetup.rc.in"
    "${TAMADO_SETUP_RC}"
    @ONLY
)
set_source_files_properties("${TAMADO_SETUP_RC}" PROPERTIES
    OBJECT_DEPENDS "${TAMADO_PAYLOAD_PATH};${TAMADO_ICON_PATH};${TAMADO_SETUP_LOCALE_RU};${TAMADO_SETUP_LOCALE_EN}"
)

add_executable(TamadoSetup WIN32
    src/installer/TamadoSetup.cpp
    src/app/InstallLogic.cpp
    src/ai/MiniJson.cpp
    "${TAMADO_SETUP_RC}"
    src/installer/TamadoSetup.manifest
)
add_dependencies(TamadoSetup Tamado)
target_include_directories(TamadoSetup PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(TamadoSetup PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    TAMADO_ENABLE_HW_REPORT=$<BOOL:${TAMADO_ENABLE_HW_REPORT}>
)
target_link_libraries(TamadoSetup PRIVATE
    user32
    gdi32
    d2d1
    dwrite
    windowscodecs
    dwmapi
    ole32
    shell32
    advapi32
    uuid
)
if(MSVC)
    target_compile_options(TamadoSetup PRIVATE /W4 /utf-8 /permissive- /EHsc)
    target_link_options(TamadoSetup PRIVATE
        /DEPENDENTLOADFLAG:0x800
        /MANIFEST:EMBED
        $<$<CONFIG:Release>:/DEBUG:NONE>
    )
endif()

set(TAMADO_LOCALE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/locales/ru.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/locales/en.json"
)
set_source_files_properties(
    src/resources/Tamado.rc
    src/resources/LocalesOnly.rc
    PROPERTIES OBJECT_DEPENDS "${TAMADO_LOCALE_FILES}"
)

add_executable(Tamado_Tests
    tests/TaskbarLayoutTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_Tests PRIVATE tamado_core)
add_test(NAME TaskbarLayoutTests COMMAND Tamado_Tests)

add_executable(Tamado_Stage2Tests
    tests/Stage2CoreTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_Stage2Tests PRIVATE tamado_core)
add_test(NAME Stage2CoreTests COMMAND Tamado_Stage2Tests)

add_executable(Tamado_V11Stage1Tests
    tests/V11Stage1Tests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V11Stage1Tests PRIVATE tamado_core)
add_test(NAME V11Stage1Tests COMMAND Tamado_V11Stage1Tests)

add_executable(Tamado_V11Stage2Tests
    tests/V11Stage2Tests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V11Stage2Tests PRIVATE tamado_core)
add_test(NAME V11Stage2Tests COMMAND Tamado_V11Stage2Tests)

add_executable(Tamado_V11Stage3Tests
    tests/V11Stage3Tests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V11Stage3Tests PRIVATE tamado_core)
add_test(NAME V11Stage3Tests COMMAND Tamado_V11Stage3Tests)

add_executable(Tamado_V11Stage4Tests
    tests/V11Stage4Tests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V11Stage4Tests PRIVATE tamado_core)
add_test(NAME V11Stage4Tests COMMAND Tamado_V11Stage4Tests)

add_executable(Tamado_AuditFixTests
    tests/AuditFixTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_AuditFixTests PRIVATE tamado_core)
add_test(NAME AuditFixTests COMMAND Tamado_AuditFixTests)

add_executable(Tamado_InstallLogicTests
    tests/InstallLogicTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_InstallLogicTests PRIVATE tamado_core)
add_test(NAME InstallLogicTests COMMAND Tamado_InstallLogicTests)

add_executable(Tamado_NotificationPolicyTests
    tests/NotificationPolicyTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_NotificationPolicyTests PRIVATE tamado_core)
add_test(NAME NotificationPolicyTests COMMAND Tamado_NotificationPolicyTests)

add_executable(Tamado_NotificationManagerTests
    tests/NotificationManagerTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_NotificationManagerTests PRIVATE tamado_core)
add_test(NAME NotificationManagerTests COMMAND Tamado_NotificationManagerTests)

add_executable(Tamado_HotkeyManagerTests
    tests/HotkeyManagerTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_HotkeyManagerTests PRIVATE tamado_core)
add_test(NAME HotkeyManagerTests COMMAND Tamado_HotkeyManagerTests)

add_executable(Tamado_CrashHandlerTests
    tests/CrashHandlerTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_CrashHandlerTests PRIVATE tamado_core)
add_test(NAME CrashHandlerTests COMMAND Tamado_CrashHandlerTests)

add_executable(Tamado_I18nTests
    tests/I18nTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_I18nTests PRIVATE tamado_core)
add_test(NAME I18nTests COMMAND Tamado_I18nTests)

add_executable(Tamado_Stage3Tests
    tests/Stage3BatteryTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_Stage3Tests PRIVATE tamado_core)
add_test(NAME Stage3BatteryTests COMMAND Tamado_Stage3Tests)

add_executable(Tamado_V13TwsTests
    tests/V13TwsTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V13TwsTests PRIVATE tamado_core)
add_test(NAME V13TwsTests COMMAND Tamado_V13TwsTests)

add_executable(Tamado_V13CpuTempTests
    tests/V13CpuTempTests.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V13CpuTempTests PRIVATE tamado_core)
add_test(NAME V13CpuTempTests COMMAND Tamado_V13CpuTempTests)

add_executable(Tamado_V13HwReportTests
    tests/V13HwReportTests.cpp
    src/diag/HwReportClient.cpp
    src/ai/HttpClient.cpp
    src/battery/wireless/HidAccess.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_V13HwReportTests PRIVATE tamado_core dxgi hid setupapi winhttp ole32)
add_test(NAME V13HwReportTests COMMAND Tamado_V13HwReportTests)

add_executable(Tamado_Stage4Tests
    tests/Stage4AiQuotaTests.cpp
    src/ai/SubprocessRunner.cpp
    src/resources/LocalesOnly.rc
)
target_link_libraries(Tamado_Stage4Tests PRIVATE tamado_core)
add_test(NAME Stage4AiQuotaTests COMMAND Tamado_Stage4Tests)

add_executable(Tamado_Stage5Tests
    tests/Stage5SettingsTests.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
)
target_link_libraries(Tamado_Stage5Tests PRIVATE
    tamado_ui tamado_core user32 gdi32 msimg32 dwmapi d2d1 dwrite d3d11 dxgi dcomp comctl32 windowscodecs powrprof wbemuuid ole32 oleaut32
)
add_test(NAME Stage5SettingsTests COMMAND Tamado_Stage5Tests)

add_executable(Tamado_Stage6Tests
    tests/Stage6UiTests.cpp
    src/ai/HttpClient.cpp
    src/app/UpdateClient.cpp
    src/resources/Tamado.rc
    src/resources/Tamado.manifest
)
target_link_libraries(Tamado_Stage6Tests PRIVATE
    tamado_ui tamado_core user32 gdi32 msimg32 comctl32 comdlg32 uxtheme ole32 oleaut32 dwmapi d2d1 dwrite d3d11 dxgi dcomp gdiplus windowscodecs powrprof wbemuuid winhttp
)
add_test(NAME Stage6UiTests COMMAND Tamado_Stage6Tests)

# ctest runs in parallel; the two suites that create windows share one hidden desktop, so never together.
set_tests_properties(Stage5SettingsTests Stage6UiTests PROPERTIES RESOURCE_LOCK desktop)
