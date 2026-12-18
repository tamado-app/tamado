<p align="center">
  <b>Русский</b> · <a href="README.en.md">English</a>
</p>

<p align="center">
  <img src="docs/images/tamado-icon.png" alt="Tamado" width="108" />
</p>

<h1 align="center">Tamado</h1>

<p align="center">
  Лёгкая мини-панель («капсула») на панели задач <b>Windows 11</b><br />
  и быстрый стеклянный центр управления компьютером
</p>

<p align="center">
  <a href="https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-setup.exe">
    <img src="https://img.shields.io/badge/%E2%AC%87%20%D0%A1%D0%BA%D0%B0%D1%87%D0%B0%D1%82%D1%8C%20%D0%B4%D0%BB%D1%8F%20Windows%2011-v1.0.0-2563EB?style=for-the-badge" alt="Скачать Tamado для Windows 11" />
  </a>
  &nbsp;
  <a href="https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-portable.zip">
    <img src="https://img.shields.io/badge/%D0%9F%D0%BE%D1%80%D1%82%D0%B0%D1%82%D0%B8%D0%B2%D0%BD%D0%B0%D1%8F%20%D0%B2%D0%B5%D1%80%D1%81%D0%B8%D1%8F-.zip-334155?style=for-the-badge" alt="Портативная версия (.zip)" />
  </a>
</p>

<p align="center">
  <sub>
    Windows 11 (x64) · Без прав администратора · Бесплатно (GPL-3.0) ·
    <a href="https://github.com/tamado-app/tamado/releases/latest">Все релизы и SHA-256</a>
  </sub>
</p>

<p align="center">
  <img src="docs/images/showcase-hero.png" alt="Tamado — стеклянная панель управления и капсула на панели задач Windows 11" width="900" />
</p>

<p align="center">
  <b>~25 МБ ОЗУ в простое</b> · <b>~0% CPU в покое</b> · <b>Один файл без прав администратора</b> · <b>Без телеметрии</b>
</p>

---

**Tamado** (*tama* — жемчужина / капсула + *mado* — окно) собирает в одном спокойном месте на панели задач всё, к чему вы тянетесь каждый день: заряд беспроводных устройств, звук и плеер, температуру ПК, таймер «Фокус» и быстрые действия. Любой блок можно выключить — отключённые модули не отображаются и не тратят ресурсы.

## Что умеет Tamado

- **Капсула на панели задач:** компактно сидит рядом с часами (или на всех мониторах сразу), показывает заряд устройств, нагрузку ПК, живые таймеры и эквалайзер плеера. Выключает микрофон в один клик, светится при включении веб-камеры, регулирует громкость колёсиком мыши и управляет музыкой жестами (**1× пауза · 2× след. · 3× пред.**).
- **Беспроводные устройства с прогнозом:** показывает заряд мышей, клавиатур и наушников (Bluetooth и ресиверы Logitech) и сам учится предсказывать, на сколько часов или дней его хватит.
- **Звук, микшер и мини-плеер:** переключение наушников, колонок и микрофона в два клика, отдельная громкость для каждого приложения и мини-плеер с живой обложкой текущего трека.
- **Режимы «Фокус» и «Не спать»:** встроенный таймер Помодоро со стеклянным мини-уведомлением и мягким звоном + запрет сна ПК и гашения экрана на нужное время с живым отсчётом прямо в капсуле.
- **Датчики ПК и быстрые действия:** CPU, RAM, температура и загрузка GPU, список самых прожорливых программ по клику, яркость экрана и режимы питания на ноутбуках. Снизу панели — скриншот, запись экрана, переключатели Bluetooth и Wi-Fi, Диспетчер задач и запуск любых ваших программ.
- **Лимиты ИИ-инструментов *(по желанию)*:** локальный мониторинг квот **Codex**, **Gemini (Antigravity)** и **OpenCode** без мелькания окон консоли. Если эти инструменты не установлены, блок скрывается сам.
- **Оформление под ваш стиль:** 4 вида поверхности (**«Тихое стекло»**, **«Жидкое стекло»**, **«Родной Windows 11»**, **«Чистый сплошной»**), тёмная и светлая темы, 5 шрифтов, 3 набора иконок, выбор любого цвета акцента и удобные Настройки с живым поиском (`Ctrl+F`).

<p align="center">
  <img src="docs/images/showcase-themes-capsule.png" alt="Стили оформления и режимы капсулы Tamado" width="900" />
</p>

<p align="center">
  <img src="docs/images/showcase-settings.png" alt="Окно настроек Tamado с живым поиском и предпросмотром" width="900" />
</p>

---

## Установка и обновление

1. **Обычная установка ([Tamado-1.0.0-win64-setup.exe](https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-setup.exe)):**
   - Ставится без прав администратора в `%LOCALAPPDATA%\Tamado\`.
   - Создаёт ярлык в меню «Пуск», при желании включает автозапуск и аккуратно удаляется через «Параметры Windows → Приложения».
2. **Портативная версия ([Tamado-1.0.0-win64-portable.zip](https://github.com/tamado-app/tamado/releases/download/v1.0.0/Tamado-1.0.0-win64-portable.zip)):**
   - Просто вытащите папку `Tamado` из архива и запустите `Tamado.exe`.
   - Все настройки хранятся внутри этой же папки (`.\data\`) благодаря файлу `tamado.portable`.

> **Если Windows показала синее окно SmartScreen:** Tamado — бесплатный проект с открытым исходным кодом без платной коммерческой подписи. Нажмите **«Подробнее» → «Выполнить в любом случае»**. Проверить подлинность файлов можно по [SHA256SUMS.txt](https://github.com/tamado-app/tamado/releases/latest/download/SHA256SUMS.txt), а саму программу легко собрать из исходников.

**Обновления:** в **Настройки → Общее → Обновления** можно включить тихую проверку новых версий раз в сутки. Скачивание, сверка контрольной суммы SHA-256 и установка запускаются только по вашему нажатию.

---

## Приватность

- **Ноль телеметрии** — программа ничего не собирает и никуда не отправляет.
- **Без прав администратора** и без установки системных драйверов.
- Все проверки обновлений идут только к официальному GitHub по HTTPS; экспорт настроек никогда не содержит токены и ключи.

---

<details>
<summary><b>Для разработчиков: архитектура и сборка из исходников</b></summary>

- **Стек:** чистый **C++20 + Win32 + софтверный Direct2D/DirectWrite** — без Electron, WebView2, WinUI 3, `SetParent` в `explorer.exe` и ядерных драйверов (`WinRing0` / `PawnIO`).
- **Системные API без UAC:** Core Audio (`IAudioSessionManager2`, `IPolicyConfig`), WinRT SMTC, Windows Media Foundation (`MFCreateSensorActivityMonitor` для камеры), `Windows.Devices.Radios` (Bluetooth/Wi-Fi), BLE GATT Battery Service + Bluetooth Classic + Logitech HID++ 2.0, WDDM/NVML/ADL, скрытый `ConPTY` для CLI.
- **Подробная архитектура:** [docs/02-architecture.md](docs/02-architecture.md) · **Дизайн-система:** [DESIGN.md](DESIGN.md).

**Требования для сборки:** Windows 11 (x64), Visual Studio 2022 / 2026 (*Desktop development with C++*, MSVC + CMake + Ninja).

```powershell
# Сборка Release и автотесты (на скрытом рабочем столе, без окон на экране)
pwsh -NoProfile -File scripts/check.ps1

# Упаковка релиза (setup.exe, portable.zip, SHA256SUMS.txt)
pwsh -NoProfile -File scripts/package-release.ps1 -Version 1.0.0
```

</details>

---

## Поддержка проекта {#support}

Если Tamado делает ваш рабочий стол удобнее:
- Поставьте звезду ⭐ репозиторию [tamado-app/tamado](https://github.com/tamado-app/tamado) и расскажите о проекте.
- Нашли ошибку или есть идея? Напишите в [Issues](https://github.com/tamado-app/tamado/issues).

---

## Лицензия

Открытый исходный код под лицензией **GNU General Public License v3.0 (GPL-3.0)** — см. [LICENSE](LICENSE). Лицензии встроенных шрифтов и наборов иконок указаны в [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
