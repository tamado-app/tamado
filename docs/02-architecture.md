# Техническая архитектура Tamado

Актуальное устройство **Tamado** (`1.0+`, GPL-3.0) на Windows 11.

## 1. Стек технологий

| Компонент | Выбор | Обоснование |
| :--- | :--- | :--- |
| Язык и сборка | **C++20** (MSVC / CMake / Ninja) | Минимум накладных расходов, прямой доступ к Win32 / COM / WinRT / HID / WDDM |
| Исполняемые файлы | **`Tamado.exe`** (один процесс) + **`TamadoSetup.exe`** (установщик без UAC) | Единый цикл сообщений и планировщик; портативный (`tamado.portable` → `.\data\`) и установленный (`%LOCALAPPDATA%\Tamado\`) режимы |
| Окна | **Чистый Win32 (`HWND`)**, `PerMonitorV2` DPI | Полный контроль над Z-order, фокусом (`WS_EX_NOACTIVATE`), `Win + D` и полноэкранным режимом; без `SetParent` в `explorer.exe` |
| Отрисовка UI | **GdiOnly + софтверный `SoftD2DCanvas`** (32-bit PBGRA DIB + Direct2D/DirectWrite) | Укладывается в ~25 МБ ОЗУ в простое и ~35–60 МБ с открытыми окнами (вместо ~55+ МБ от GPU-драйвера при постоянном аппаратном D2D) |
| Стекло и темы | **DWM (`DwmSetWindowAttribute`) + живой захват фона** | 4 стиля (`Тихое стекло`, `Жидкое стекло`, `Родной Windows 11`, `Чистый сплошной`), токены в `src/ui/DesignTokens.h`; автооткат на системный Acrylic и High Contrast |
| Шрифты и иконки | **`Segoe UI Variable` (по умолчанию) / `Inter` / `Golos Text` / `Onest` / `IBM Plex Sans`** + **`Phosphor` / `Lucide` / `Fluent`** | Встроенные шрифты (OFL) без установки в систему + векторные пути `ID2D1PathGeometry` (MIT/ISC) + извлечение родных `.exe`-иконок |
| Конфигурация | **JSON (`config.json`)** + экспорт/импорт без секретов | Хранится в `%LOCALAPPDATA%\Tamado\` (или `.\data\` в портативном режиме с маркером `tamado.portable`); предыдущая версия — `config.json.bak`, повреждённый файл — `config.bad-*.json` |
| Секреты | **Windows Credential Manager / DPAPI (`CryptProtectData`)** | Строго текущий пользователь (без `CRYPTPROTECT_LOCAL_MACHINE`); чужие сессии CLI только для чтения |
| Обновления | **GitHub Releases (`tamado-app/tamado`)** | Тихая проверка раз в сутки + кнопка «Проверить сейчас», тихий маячок (точка у Настроек и пункт в трее) + одноразовое отключаемое мини-уведомление (`NotificationPolicy`), строгий HTTPS, обязательная проверка SHA-256 через Windows `BCrypt`, установка строго по клику |

---

## 2. Структура процесса и потоки

```text
Tamado.exe
├── UI Thread (Win32 message loop)
│   ├── TaskbarTracker       — Shell_TrayWnd (+ Shell_SecondaryTrayWnd): XAML-панель через UI Automation,
│   │                          классическая (StartAllBack / ExplorerPatcher) через окна Win32;
│   │                          SetWinEventHook, TaskbarCreated, fullscreen & auto-hide
│   ├── CapsuleWindow        — компактный HUD на панели задач (без перехвата фокуса)
│   ├── PopupWindow          — всплывающая панель управления (ресурсы освобождаются при скрытии)
│   ├── PopoverWindow        — переиспользуемое стеклянное мини-окно поверх панели
│   ├── ToastWindow          — единое стеклянное мини-уведомление (Фокус, новая версия; 0 байт в простое)
│   ├── SettingsWindow       — единый холст SoftD2DCanvas, создаётся по клику и уничтожается при закрытии
│   ├── DesignTokens / UiFonts / VectorIcons — единые токены, шрифты и векторные иконки
│   └── TrayIcon             — иконка трея для быстрого доступа, паузы/выхода и восстановления
│
├── AppController & Scheduler — скрытое окно верхнего уровня (получает широковещательные сообщения),
│                              таймеры по событию, отключение неактивных модулей; жизненный цикл ОС —
│                              ActivityGate (сон / погасший экран / Win + L / отключённый сеанс → пауза всех
│                              опросов и анимаций, после — восстановление 0,4 / 1,5 / 5 с), успокоение
│                              дисплея 700 мс после WM_DISPLAYCHANGE / смены DPI, плоский режим в RDP
│
└── Worker Threads (вне UI-потока — никогда не блокируют открытие панели)
    ├── SystemSensors        — CPU (% Processor Utility), RAM, GPU % (формула Диспетчера задач) / VRAM / °C
    │                          (WDDM / NVML / AMD ADLX / Intel Level Zero, D3cold Guard), диск (IOCTL_DISK_PERFORMANCE), сеть (Underlay-First),
    │                          Топ-3 (NtQuerySystemInformation); чистая математика — SensorMath
    ├── Audio & Media        — Core Audio (IMMDeviceEnumerator, IAudioEndpointVolume, микшер сессий, короткие имена
    │                          устройств — AudioNaming),
    │                          IPolicyConfig, WinRT SMTC (с обложками), CameraController (Media Foundation),
    │                          RadioController (BT/Wi-Fi без UAC), KeepAwake и FocusTimer
    ├── BatteryManager       — единый реестр (ContainerId) + BLE GATT, Bluetooth Classic PnP, Logitech HID++ 2.0,
    │                          ядро 2.4 ГГц (src/battery/wireless/), геймпады (WGI / XInput),
    │                          самообучающийся прогноз времени работы (BatteryForecast)
    ├── DiagnosticsExport    — по клику: summary.md + diagnostics.json + .zip без личных данных (поток-исполнитель)
    ├── AiQuotaManager       — независимые адаптеры (Codex CLI, Google Antigravity, OpenCode; Claude жёстко заблокирован)
    └── UpdateClient         — проверка релизов GitHub, скачивание, BCrypt SHA-256, запуск обновления
                               (InstallLogic — общий с TamadoSetup: выбор папки, ожидание процесса, замена exe,
                               скрипты обновления и удаления, журнал `logs\update.log`)
```

---

## 3. Бюджет ресурсов

- **Капсула в простое:** цель **≤ 45 МБ** частного рабочего набора (`Private Working Set`, колонка «Память» Диспетчера задач). Факт на скрытом бенчмарке (`v1.1.0`): **~5,7 МБ PrivateWS** (~27,5 МБ Working Set); полный процесс с фоновыми службами в простое — **~11 МБ PrivateWS**.
- **С открытым попапом:** цель **≤ 80 МБ** Private Working Set (факт после 200 циклов открытия/закрытия: **~20,7 МБ PrivateWS** / ~44,8 МБ Working Set).
- **Запасная температура GPU:** используется только там, где WDDM её не отдаёт (после 3 подряд пропусков); загруженный AMD ADLX добавляет ~9,5 МБ Private (замер на Radeon 780M) и остаётся загруженным (каждый цикл загрузки/выгрузки оставляет ~0,25 МБ); при росте больше 24 МБ библиотека закрывается.
- **CPU в простое:** **~0%** (≤ 0,1% одного логического ядра). Все анимации запускаются по событию и останавливают таймер после последнего кадра.
- **Контроль утечек:** 0 утечек GDI и USER после 200 циклов открытия/закрытия попапа и Настроек.

---

## 4. Ключевые модули

### Позиционирование на панели задач (`src/taskbar/`)
- Определение свободного пространства между центром и треем через **UI Automation** (`BoundingRectangle`) на основной (`Shell_TrayWnd`) и дополнительных (`Shell_SecondaryTrayWnd`) панелях задач с защитным отступом `6–8 DIP` и сохранением последней валидной геометрии на 1-кадровых сбоях UIA.
- **Двухрежимная привязка:** есть `Windows.UI.Composition.DesktopWindowContentBridge` — XAML-панель Windows 11 (UIA выше); нет — классическая панель StartAllBack / ExplorerPatcher: трей = `TrayNotifyWnd` (на дополнительной — `ClockButton`), кнопки = UIA-потомки `MSTaskListWClass` (чистая `ComputeClassicTaskbarEdges`). Пустые прямоугольники при раннем старте — повтор; вертикальная панель — капсула скрыта; панель сверху — панель Tamado раскрывается вниз. Капсула, которую не удалось разместить, повторяется 10 раз по 300 мс, затем раз в 2 с.
- Три режима размещения (справа у трея, слева в углу, справа с автопереносом влево) и переключение мониторов (`Только основной` / `На всех экранах`) с независимым DPI, автоскрытием и детектором полноэкранного режима на каждом мониторе.
- Корректное скрытие в полноэкранном режиме (`SHQueryUserNotificationState` с проверкой активного монитора + проверка окон поверх своей панели задач с фильтрацией `Xaml_WindowedPopupClass` / `WS_EX_TOOLWINDOW`), при автоскрытии панели и восстановление после `Win + D` и перезапуска `explorer.exe`.

### Беспроводные устройства (`src/battery/`)
- Объединение источников по `ContainerId` (BLE GATT `0x180F/0x2A19` без `MaintainConnection`, Bluetooth Classic `DEVPKEY_Bluetooth_Battery`, Logitech HID++ 2.0 `0x1004/0x1000/0x1001`).
- `BatteryForecast`: самообучающийся прогноз оставшегося времени с сохранением текущего прогресса (`trackers`) между перезапусками/сном/отключениями устройств, поддержкой грубых шагов 5–10% (готовность после 1 чистого шага ≥5% или 3 шагов по 1%) и разделением активности/простоя.

### Ядро 2.4 ГГц и геймпадов (`src/battery/wireless/`)
- **Единый проход** `EnumerateHidCollections` (`SetupDiGetClassDevs`, открытие только с `dwDesiredAccess = 0`: атрибуты, `HidP_GetCaps`, Report ID, battery usages, product string) — общий для HID++ и всех семейств; повтор по `WM_DEVICECHANGE` (`RegisterDeviceNotification` на `GUID_DEVINTERFACE_HID`, дебаунс 1,5 с) или раз в 10 мин.
- **Профили** (`DeviceProfiles.cpp`): `constexpr`-таблица + необязательный `device_profiles.json` в папке данных (только добавить VID:PID к существующему семейству или выключить встроенный профиль; правила `Forbidden` не отключаются). `AssignCollections` + `PollContext::Claim(vid, pid)`: правило с большим приоритетом забирает устройство целиком, остальные (включая HID++ и стандартный HID) его не трогают.
- **Семейства Волны 1** (чистые декодеры `WirelessProtocols.cpp` без `<windows.h>`): Beken/Xenta и Rapoo — пассивно, постоянный хендл `GENERIC_READ` + `HidD_SetNumInputBuffers(64)`; Sony — пассивно ≤ 300 мс за тик; CompX 17B (+ Areson с двумя хендлами), CompX KB `0x13 0x4A`, SONiX `20 01`, Razer 90 B, G435 rev.2 (ровно 4 шага, раз в 5 мин) — активно; стандартный HID `0x06:0x20` / `0x85:0x66` — только незанятые устройства без «рискованных» ODM-VID; Xbox — `Windows.Gaming.Input` (загружается только при подключённом XInput-геймпаде) + XInput.
- **Волна 2** (`WirelessHidWave2.cpp`): семейства, которые шлют запросы (`IsExperimentalActiveFamily`), работают только при включённой настройке «Расширенная поддержка USB-донглов (бета)» (по умолчанию выкл.); пассивные слушатели (HS80 RGB, Cloud III, Model I 2) включены всегда. Feature-запросы — overlapped с дедлайном 500 мс (`FeatureChannel`).
- **Опрос**: каждое устройство — своя задача, задачи параллельно, каждая операция с абсолютным дедлайном `GetTickCount64()` и отменой (`CancelIoEx`). Активные запросы на паузе в полноэкранной игре (настройка, по умолчанию вкл.) и после 10 мин простоя; выход из игры — одно немедленное чтение. Минимальные интервалы профилей (G435 — 5 мин) и отступ для ресиверов, ни разу не ответивших (5 → 10 → 20 → 40 мин → 1 ч).
- **Санитайзер** (`BatterySanitizer.cpp`): Grace Period 30 мин без «0%», Warmup Gate, фильтр ложных 100% на кабеле, склейка «ресивер + кабель» по логическому ключу (`rapoo:<PID>`, `beken:<модель>`), подсказки `NoteOnly` для известных устройств, которые мы не трогаем (G435 rev.1).

### Аудио, камера, плеер и питание (`src/audio/`, `src/app/WinTheme.cpp`)
- Core Audio + кэшированный `IAudioEndpointVolume*` + троттлинг записи при перетаскивании ползунка (~35 мс) для плавной работы с Bluetooth-наушниками.
- Посессионный микшер приложений (`IAudioSessionManager2`), переключение устройств вывода/микрофона (`IPolicyConfig` без UAC).
- WinRT SMTC с асинхронным декодированием мини-обложек (отложенный доопрос при запаздывании `Thumbnail` у плееров) и расчётом доминирующего цвета свечения.
- Камера: живой событийный индикатор активности через Windows Media Foundation (`MFCreateSensorActivityMonitor`, динамическая загрузка без UAC) + переход в `ms-settings:privacy-webcam`.
- Радиомодули, фокус и питание: переключатели Bluetooth/Wi-Fi без UAC (`Windows.Devices.Radios`), автономный таймер «Фокус» (Помодоро) со стеклянным уведомлением и настраиваемым звуком, режим «Не спать» (`SetThreadExecutionState`) со своим таймером, нативный `powrprof.dll` (`PowerSetActiveOverlayScheme`) и яркость экрана ноутбука через WMI `WmiMonitorBrightnessMethods`.

### Датчики ПК (`src/sensors/`)
- CPU (`GetSystemTimes`), RAM (`GlobalMemoryStatusEx`), GPU/VRAM/температура (WDDM `D3DKMTQueryAdapterInfo` → NVML → AMD ADLX / Intel Level Zero без ядерных драйверов: `GpuVendorTemp`, библиотеки драйвера только из System32 и только при наличии адаптера этого производителя, вызовы под SEH; Intel IGCL не используется — лицензия заголовков несовместима с GPL), сеть (`GetIfTable2`), диски и топ-3 процессов по CPU/RAM (тяжёлые счётчики запрашиваются только при открытой панели).

### Трекер ИИ-лимитов (`src/ai/`)
- **OpenAI Codex CLI:** локальный JSON-RPC (`codex app-server --listen stdio://`, `account/rateLimits/read`), резерв — чтение `~/.codex/auth.json` (read-only).
- **Google Antigravity:** локальный CLI / локальный HTTPS language server (только чтение, без отключения TLS).
- **OpenCode:** подписка Go + локальная оценочная аналитика.
- **Claude / Anthropic — жёсткий тройной запрет:** заблокирован в `ConfigStore`, `AiQuotaManager`, `HttpClient` (`anthropic.com`, `claude.ai`) и `SubprocessRunner` (`claude*`).
- **Запуск дочерних CLI:** изолированные ошибки, экспоненциальный backoff при `429`, отображение `stale` при обрыве сети, запуск строго через виртуальную консоль `ConPTY` на скрытом рабочем столе без мелькания терминала.
