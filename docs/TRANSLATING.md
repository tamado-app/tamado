# Translating Tamado

Tamado uses flat UTF-8 JSON locale files with zero external dependencies. You can add or test a translation without recompiling `Tamado.exe`.

## Quick start (test live without building)

1. Copy [`src/resources/locales/en.json`](../src/resources/locales/en.json) as your starting template.
2. Rename it to your language code (ISO 639-1, e.g. `de.json`, `uk.json`, `fr.json`, `es.json`, `ja.json`).
3. Update the `_meta.*` header keys at the top of the file:
   ```json
   {
     "_meta.name": "Deutsch",
     "_meta.locale": "de-DE",
     "_meta.decimal": ",",
     ...
   }
   ```
   - `_meta.name` — native language name shown in **Settings → General → Language**.
   - `_meta.locale` — BCP-47 tag used by DirectWrite for typography and text shaping.
   - `_meta.decimal` — decimal separator (`"."` or `","`).
4. Place the file in your Tamado data folder:
   - **Installed mode:** `%LOCALAPPDATA%\Tamado\locales\<code>.json`
   - **Portable mode:** `<folder with Tamado.exe>\data\locales\<code>.json`
5. Open **Tamado → Settings → General → Language** and select your language. Changes apply immediately without restarting Tamado.

> You can also override individual strings of a built-in language (`ru.json` or `en.json`) by placing a partial JSON file with the same name in `locales\`. Missing keys automatically fall back to built-in English.

## Translation rules

### Placeholders
Keep named placeholders like `{name}`, `{count}`, `{percent}`, `{version}`, `{size}` intact and spelled identically to `en.json`. You may move them to any position that sounds natural in your language.

### Plural forms
Tamado follows CLDR plural rules:
- **English and most languages** use `.one` (`n == 1`) and `.other` (`n != 1`).
- **Russian / Ukrainian / Belarusian** (`ru`, `uk`, `be`) use `.one` (1, 21…), `.few` (2–4, 22–24…), and `.many` (0, 5–20, 25…).

Example:
```json
"settings.search.found.one": "{count} item",
"settings.search.found.other": "{count} items"
```

### Compact UI budget
Tamado is a compact taskbar capsule and a narrow 330–400 DIP popup panel:
- Keep capsule and button labels short (ideally 1–2 words, matching the length of `en.json`).
- Keep uppercase section headers concise so they stay on a single line.
- Avoid developer jargon in user-facing labels.

## Contributing a translation

1. Place your finished `<lang>.json` in `src/resources/locales/` (and optionally update `src/installer/locales/setup-<lang>.json`).
2. Run the automated parity and placeholder validation:
   ```powershell
   pwsh -NoProfile -File scripts/check-i18n.ps1
   ```
3. Open a pull request on GitHub with a screenshot of the main panel and Settings window in your language.
