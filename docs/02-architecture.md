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
| Конфигурация | **JSON (`config.json`)** + экспорт/импорт без секретов | Хранится в `%LOCALAPPDATA%\Tamado\` (или `.\data\` в портативном режиме с маркером `tamado.portable`) |
| Секреты | **Windows Credential Manager / DPAPI (`CryptProtectData`)** | Строго текущий пользователь (без `CRYPTPROTECT_LOCAL_MACHINE`); чужие сессии CLI только для чтения |
| Обновления | **GitHub Releases (`tamado-app/tamado`)** | Тихая проверка раз в сутки + кнопка «Проверить сейчас», строгий HTTPS, обязательная проверка SHA-256 через Windows `BCrypt`, установка строго по клику |

---

## 2. Структура процесса и потоки

```text
Tamado.exe
├── UI Thread (Win32 message loop)
│   ├── TaskbarTracker       — Shell_TrayWnd (+ Shell_SecondaryTrayWnd), UI Automation,
│   │                          SetWinEventHook, TaskbarCreated, WM_DPICHANGED, fullscreen & auto-hide
│   ├── CapsuleWindow        — компактный HUD на панели задач (без перехвата фокуса)
│   ├── PopupWindow          — всплывающая панель управления (ресурсы освобождаются при скрытии)
│   ├── PopoverWindow        — переиспользуемое стеклянное мини-окно поверх панели
│   ├── FocusToastWindow     — стеклянное мини-уведомление таймера «Фокус» (по событию)
│   ├── SettingsWindow       — единый холст SoftD2DCanvas, создаётся по клику и уничтожается при закрытии
│   ├── DesignTokens / UiFonts / VectorIcons — единые токены, шрифты и векторные иконки
│   └── TrayIcon             — иконка трея для быстрого доступа, паузы/выхода и восстановления
│
├── AppController & Scheduler — таймеры по событию, отключение неактивных модулей
│
└── Worker Threads (вне UI-потока — никогда не блокируют открытие панели)
    ├── SystemSensors        — CPU (GetSystemTimes), RAM, GPU/VRAM/°C (WDDM/NVML/ADL), Disk, Net, Top-3 процессов
    ├── Audio & Media        — Core Audio (IMMDeviceEnumerator, IAudioEndpointVolume, микшер сессий),
    │                          IPolicyConfig, WinRT SMTC (с обложками), CameraController (Media Foundation),
    │                          RadioController (BT/Wi-Fi без UAC), KeepAwake и FocusTimer
    ├── BatteryManager       — единый реестр (ContainerId) + BLE GATT, Bluetooth Classic PnP, Logitech HID++ 2.0,
    │                          самообучающийся прогноз времени работы (BatteryForecast)
    ├── AiQuotaManager       — независимые адаптеры (Codex CLI, Google Antigravity, OpenCode; Claude жёстко заблокирован)
    └── UpdateClient         — проверка релизов GitHub, скачивание, BCrypt SHA-256, запуск обновления
```

---

## 3. Бюджет ресурсов

- **Капсула в простое:** цель **≤ 45 МБ** Working Set (факт на скрытом тесте: **~25,1 МБ**, Private ~7,8 МБ).
- **С открытым попапом:** цель **≤ 80 МБ** Working Set (факт после 200 циклов: **~34,5 МБ** первое открытие, **~42,5 МБ** после 200×; Настройки + панель **~60,3 МБ**).
- **CPU в простое:** **~0%** (≤ 0,1% одного логического ядра). Все анимации запускаются по событию и останавливают таймер после последнего кадра.
- **Контроль утечек:** стабильные счётчики GDI и USER после циклов открытия/закрытия попапа и Настроек.

---

## 4. Ключевые модули

### Позиционирование на панели задач (`src/taskbar/`)
- Определение свободного пространства между центром и треем через **UI Automation** (`BoundingRectangle`) на основной (`Shell_TrayWnd`) и дополнительных (`Shell_SecondaryTrayWnd`) панелях задач с защитным отступом `6–8 DIP` и сохранением последней валидной геометрии на 1-кадровых сбоях UIA.
- Три режима размещения (справа у трея, слева в углу, справа с автопереносом влево) и переключение мониторов (`Только основной` / `На всех экранах`) с независимым DPI, автоскрытием и детектором полноэкранного режима на каждом мониторе.
- Корректное скрытие в полноэкранном режиме (`SHQueryUserNotificationState` с проверкой активного монитора + проверка окон поверх своей панели задач с фильтрацией `Xaml_WindowedPopupClass` / `WS_EX_TOOLWINDOW`), при автоскрытии панели и восстановление после `Win + D` и перезапуска `explorer.exe`.

### Беспроводные устройства (`src/battery/`)
- Объединение источников по `ContainerId` (BLE GATT `0x180F/0x2A19` без `MaintainConnection`, Bluetooth Classic `DEVPKEY_Bluetooth_Battery`, Logitech HID++ 2.0 `0x1004/0x1000/0x1001`).
- `BatteryForecast`: самообучающийся прогноз оставшегося времени с сохранением текущего прогресса (`trackers`) между перезапусками/сном/отключениями устройств, поддержкой грубых шагов 5–10% (готовность после 1 чистого шага ≥5% или 3 шагов по 1%) и разделением активности/простоя.

### Аудио, камера, плеер и питание (`src/audio/`, `src/app/WinTheme.cpp`)
- Core Audio + кэшированный `IAudioEndpointVolume*` + троттлинг записи при перетаскивании ползунка (~35 мс) для плавной работы с Bluetooth-наушниками.
- Посессионный микшер приложений (`IAudioSessionManager2`), переключение устройств вывода/микрофона (`IPolicyConfig` без UAC).
- WinRT SMTC с асинхронным декодированием мини-обложек (отложенный доопрос при запаздывании `Thumbnail` у плееров) и расчётом доминирующего цвета свечения.
- Камера: живой событийный индикатор активности через Windows Media Foundation (`MFCreateSensorActivityMonitor`, динамическая загрузка без UAC) + переход в `ms-settings:privacy-webcam`.
- Радиомодули, фокус и питание: переключатели Bluetooth/Wi-Fi без UAC (`Windows.Devices.Radios`), автономный таймер «Фокус» (Помодоро) со стеклянным уведомлением и настраиваемым звуком, режим «Не спать» (`SetThreadExecutionState`) со своим таймером, нативный `powrprof.dll` (`PowerSetActiveOverlayScheme`) и яркость экрана ноутбука через WMI `WmiMonitorBrightnessMethods`.

### Датчики ПК (`src/sensors/`)
- CPU (`GetSystemTimes`), RAM (`GlobalMemoryStatusEx`), GPU/VRAM/температура (WDDM `D3DKMTQueryAdapterInfo` + NVML/ADL без ядерных драйверов), сеть (`GetIfTable2`), диски и топ-3 процессов по CPU/RAM (тяжёлые счётчики запрашиваются только при открытой панели).

### Трекер ИИ-лимитов (`src/ai/`)
- **OpenAI Codex CLI:** локальный JSON-RPC (`codex app-server --listen stdio://`, `account/rateLimits/read`), резерв — чтение `~/.codex/auth.json` (read-only).
- **Google Antigravity:** локальный CLI / локальный HTTPS language server (только чтение, без отключения TLS).
- **OpenCode:** подписка Go / Zen PAYG + локальная оценочная аналитика.
- **Claude / Anthropic — жёсткий тройной запрет:** заблокирован в `ConfigStore`, `AiQuotaManager`, `HttpClient` (`anthropic.com`, `claude.ai`) и `SubprocessRunner` (`claude*`).
- **Запуск дочерних CLI:** изолированные ошибки, экспоненциальный backoff при `429`, отображение `stale` при обрыве сети, запуск строго через виртуальную консоль `ConPTY` на скрытом рабочем столе без мелькания терминала.
