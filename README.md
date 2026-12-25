<p align="center">
  <b>Русский</b> · <a href="README.en.md">English</a>
</p>

<p align="center">
  <img src="docs/images/tamado-icon.png" alt="Tamado" width="108" />
</p>

<h1 align="center">Tamado</h1>

<p align="center">
  Лёгкая капсула на панели задач <b>Windows 11</b> и стеклянный центр управления ПК
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Windows%2011-x64-0078D4?style=flat-square" alt="Windows 11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B20-Win32%20%2F%20Direct2D-5C6BC0?style=flat-square" alt="C++20 Win32 Direct2D" />
  <img src="https://img.shields.io/badge/RAM-~25%20%D0%9C%D0%91-2E9E6B?style=flat-square" alt="RAM ~25 MB" />
  <img src="https://img.shields.io/badge/CPU-~0%25%20%D0%B2%20%D0%BF%D1%80%D0%BE%D1%81%D1%82%D0%BE%D0%B5-2E9E6B?style=flat-square" alt="CPU ~0% idle" />
  <img src="https://img.shields.io/badge/License-GPL--3.0-475569?style=flat-square" alt="GPL-3.0" />
</p>

<p align="center">
  <a href="https://github.com/tamado-app/tamado/releases/latest"><img src="https://img.shields.io/badge/-%D0%A1%D0%BA%D0%B0%D1%87%D0%B0%D1%82%D1%8C%20Tamado-2563EB?style=for-the-badge" alt="Скачать Tamado" /></a>
  &nbsp;
  <a href="#support"><img src="https://img.shields.io/badge/-%D0%9F%D0%BE%D0%B4%D0%B4%D0%B5%D1%80%D0%B6%D0%B0%D1%82%D1%8C%20%D0%BF%D1%80%D0%BE%D0%B5%D0%BA%D1%82-334155?style=for-the-badge" alt="Поддержать проект" /></a>
</p>

<p align="center">
  <sub>
    Прямые ссылки:
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-setup.exe">Установщик (.exe)</a> ·
    <a href="https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-portable.zip">Портативная (.zip)</a> ·
    Без прав администратора ·
    <a href="https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt">SHA-256</a>
  </sub>
</p>

<p align="center">
  <img src="docs/images/showcase-hero.png" alt="Tamado — стеклянная панель управления и капсула на панели задач Windows 11" width="900" />
</p>

---

**Tamado** (*tama* — жемчужина / капсула + *mado* — окно) собирает в одном спокойном месте на панели задач всё, к чему вы тянетесь каждый день: заряд беспроводных устройств, звук и плеер, температуру ПК, таймер «Фокус» и быстрые действия. Любой блок можно выключить — отключённые модули не отображаются и не тратят ресурсы.

## Что умеет Tamado

- **Капсула на панели задач:** компактно сидит рядом с часами (или на всех мониторах сразу), показывает заряд устройств, нагрузку ПК, живые таймеры и эквалайзер плеера. Выключает микрофон в один клик, светится при включении веб-камеры, регулирует громкость колёсиком мыши и управляет музыкой жестами (**1× пауза · 2× след. · 3× пред.**).
- **Беспроводные устройства с прогнозом:** показывает заряд мышей, клавиатур, наушников и геймпадов — по Bluetooth и Bluetooth LE (включая Logitech BLE `HID++` и сплит-клавиатуры ZMK), через 2.4 ГГц ресиверы популярных брендов (Logitech, Razer, Attack Shark, VGN / VXE, AULA, Rapoo и др.; расширенная поддержка SteelSeries, Corsair, HyperX, ASUS ROG и Glorious в бета-режиме включается в Настройках), а также AirPods / Beats и популярные TWS-наушники (Google Fast Pair, Samsung Galaxy Buds, OPPO / OnePlus / Realme, Sony, JBL, Anker Soundcore, Huawei) с чипами **«Л · П · Кейс»** — и сам учится предсказывать, на сколько часов или дней хватит заряда. Любое устройство можно переименовать, скрыть или удалить; диагностику без личных данных можно собрать в один клик.
- **Звук, микшер и мини-плеер:** переключение наушников, колонок и микрофона в два клика, отдельная громкость для каждого приложения и мини-плеер с живой обложкой текущего трека.
- **Режимы «Фокус» и «Не спать»:** встроенный таймер Помодоро со стеклянным мини-уведомлением и мягким звоном + запрет сна ПК и гашения экрана на нужное время с живым отсчётом прямо в капсуле.
- **Спокойные отключаемые уведомления:** аккуратные подсказки о низком/критическом заряде, полной зарядке (100%), ИИ-лимитах и новых версиях — с защитой от спама, отдельным мягким звуком и автоматической тишиной в полноэкранных играх и видео. Любую категорию или все уведомления сразу можно выключить в Настройках.
- **Глобальные горячие клавиши *(по желанию)*:** управление панелью на мониторе с курсором, микрофоном, переключением вывода звука и таймером «Фокус» из любой программы через официальный `RegisterHotKey` Windows (по умолчанию выключены, 0% CPU и без перехвата клавиатуры).
- **Датчики ПК и быстрые действия:** CPU, RAM, температура и загрузка GPU, температура процессора без прав администратора и драйверов ядра (подхватывает запущенные Core Temp, LibreHardwareMonitor, MSI Afterburner, HWiNFO64 или AIDA64, а на ноутбуках с живым датчиком показывает температуру платы), список самых прожорливых программ по клику, яркость экрана и режимы питания на ноутбуках. Снизу панели — скриншот, запись экрана, переключатели Bluetooth и Wi-Fi, Диспетчер задач и запуск любых ваших программ.
- **Лимиты ИИ-инструментов *(по желанию)*:** локальный мониторинг квот **Codex**, **Gemini (Antigravity)** и **OpenCode** без мелькания окон консоли. Если эти инструменты не установлены, блок скрывается сам.
- **Русский, English и свои переводы:** интерфейс и установщик автоматически подстраиваются под язык Windows и переключаются мгновенно без перезапуска; добавить новый язык можно одним JSON-файлом ([docs/TRANSLATING.md](docs/TRANSLATING.md)).
- **Оформление под ваш стиль:** 4 вида поверхности (**«Тихое стекло»**, **«Жидкое стекло»**, **«Родной Windows 11»**, **«Чистый сплошной»**), тёмная и светлая темы, 5 шрифтов, 3 набора иконок, выбор любого цвета акцента и удобные Настройки с живым поиском (`Ctrl+F`).

<p align="center">
  <img src="docs/images/showcase-themes-capsule.png" alt="Стили оформления и режимы капсулы Tamado" width="900" />
</p>

<p align="center">
  <img src="docs/images/showcase-settings.png" alt="Окно настроек Tamado с живым поиском и предпросмотром" width="900" />
</p>

---

## Установка и обновление

1. **Обычная установка ([Tamado-1.3.1-win64-setup.exe](https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-setup.exe)):**
   - Ставится без прав администратора в `%LOCALAPPDATA%\Tamado\`.
   - Создаёт ярлык в меню «Пуск», при желании включает автозапуск и аккуратно удаляется через «Параметры Windows → Приложения».
2. **Портативная версия ([Tamado-1.3.1-win64-portable.zip](https://github.com/tamado-app/tamado/releases/download/v1.3.1/Tamado-1.3.1-win64-portable.zip)):**
   - Просто вытащите папку `Tamado` из архива и запустите `Tamado.exe`.
   - Все настройки хранятся внутри этой же папки (`.\data\`) благодаря файлу `tamado.portable`.

> **Если Windows показала синее окно SmartScreen:** Tamado — бесплатный проект с открытым исходным кодом без платной коммерческой подписи. Нажмите **«Подробнее» → «Выполнить в любом случае»**. Проверить подлинность файлов можно по [SHA256SUMS.txt](https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt), а саму программу легко собрать из исходников.

**Обновления:** в **Настройки → Общее → Обновления** можно включить тихую проверку новых версий раз в сутки. Скачивание, сверка контрольной суммы SHA-256 и установка запускаются только по вашему нажатию.

---

## Приватность

- **100% офлайн по умолчанию** — без фоновой телеметрии, трекеров и рекламных SDK.
- **Без прав администратора** и без установки системных драйверов ядра.
- **Отчёт о совместимости устройств — строго по вашему желанию:** можно отправить обезличенные коды модели в один клик из **Настройки → Устройства** (с предпросмотром точного JSON под ссылкой «Показать технические данные») или отметить снятую по умолчанию галочку в установщике. Личные данные, имена устройств, серийники, MAC-адреса и IP никогда не сохраняются; подробности и способы полного отключения (включая групповую политику) описаны в [PRIVACY.md](PRIVACY.md).
- Все проверки обновлений идут только к официальному GitHub по HTTPS; экспорт настроек и локальный журнал сбоев никогда не содержат личных данных, имён пользователя, токенов и ключей.

---

<details>
<summary><b>Для разработчиков: архитектура и сборка из исходников</b></summary>

- **Стек:** чистый **C++20 + Win32 + софтверный Direct2D/DirectWrite** — без Electron, WebView2, WinUI 3, `SetParent` в `explorer.exe` и ядерных драйверов (`WinRing0` / `PawnIO`).
- **Системные API без UAC:** Core Audio (`IAudioSessionManager2`, `IPolicyConfig`), WinRT SMTC, Windows Media Foundation (`MFCreateSensorActivityMonitor` для камеры), `Windows.Devices.Radios` (Bluetooth/Wi-Fi), BLE GATT Battery Service + Bluetooth Classic + Win32 RFCOMM (TWS) + Logitech HID++ 2.0, WDDM/NVML + AMD ADLX / Intel Level Zero (GPU), read-only IPC / ACPI (температура CPU), скрытый `ConPTY` для CLI.
- **Подробная архитектура:** [docs/02-architecture.md](docs/02-architecture.md) · **Дизайн-система:** [DESIGN.md](DESIGN.md).

**Требования для сборки:** Windows 11 (x64), Visual Studio 2022 / 2026 (*Desktop development with C++*, MSVC + CMake + Ninja).

```powershell
# Сборка Release и автотесты (на скрытом рабочем столе, без окон на экране)
pwsh -NoProfile -File scripts/check.ps1

# Упаковка релиза (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.3.1
```

</details>

---

<a id="support"></a>
## Поддержка проекта

Tamado развивается как бесплатный открытый проект без рекламы и подписок. Если программа делает ваш Windows 11 удобнее, вы можете поддержать её развитие:

<p>
  <a href="https://yoomoney.ru/fundraise/1M8EUAGGFMB.261218"><img src="https://img.shields.io/badge/-%D0%9F%D0%BE%D0%B4%D0%B4%D0%B5%D1%80%D0%B6%D0%B0%D1%82%D1%8C%20%D1%87%D0%B5%D1%80%D0%B5%D0%B7%20%D0%AEMoney-7C3AED?style=for-the-badge" alt="Поддержать через ЮMoney" /></a>
  &nbsp;
  <a href="https://github.com/tamado-app/tamado"><img src="https://img.shields.io/badge/-%D0%9F%D0%BE%D1%81%D1%82%D0%B0%D0%B2%D0%B8%D1%82%D1%8C%20%D0%B7%D0%B2%D0%B5%D0%B7%D0%B4%D1%83%20%E2%AD%90-334155?style=for-the-badge" alt="Поставить звезду на GitHub" /></a>
</p>

- Поставьте звезду репозиторию и расскажите о Tamado тем, кому пригодится лёгкая панель для Windows 11.
- Нашли ошибку или есть идея для новой версии? Напишите в [Issues](https://github.com/tamado-app/tamado/issues).

---

## Лицензия

Открытый исходный код под лицензией **GNU General Public License v3.0 (GPL-3.0)** — см. [LICENSE](LICENSE) и дополнительное разрешение по разделу 7 GPL-3.0 для read-only мостов сторонних мониторов ([LICENSE-EXCEPTION.txt](LICENSE-EXCEPTION.txt)). Лицензии встроенных шрифтов и наборов иконок указаны в [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt). История изменений — в [CHANGELOG.md](CHANGELOG.md).
