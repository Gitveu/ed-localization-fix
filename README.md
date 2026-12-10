**Русский** | [English](README.en.md)

# ED RU FIX

Рантайм-фикс русской локализации, шрифтов и UI для **Elite Dangerous** (`4.5.0.0`) через прокси-библиотеку `DINPUT8.dll`. Оригинальные файлы игры и архивы `Win64` на диске не изменяются.

<table>
  <tr>
    <th width="50%">До фикса (квадраты вместо кириллицы)</th>
    <th width="50%">После фикса</th>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/chat-before.png"><img src="docs/images/chat-before.png" alt="Чат до фикса" width="400"></a><br>
      <sub><a href="docs/images/chat-before.png">Открыть в полном размере</a></sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/chat-after.png"><img src="docs/images/chat-after.png" alt="Чат после фикса" width="400"></a><br>
      <sub><a href="docs/images/chat-after.png">Открыть в полном размере</a></sub>
    </td>
  </tr>
</table>

## Возможности

- **Шрифты и кириллица:** устраняет квадраты на экранах UI, баг `Ь → Й` в `Euro Caps` и пропущенные `Ь` / `Ъ` + кернинг на 3D-терминалах Odyssey (`TextMesh`).
- **Опциональный EN-стиль шрифтов (`ed_custom_fonts.gfx`):** сохраняет фирменные английские шрифты (`Euro Caps`, `Telegrama Render`, `Sintony`) с дописанной кириллицей (по умолчанию выключено, включается в оверлее).
- **Исправления текста:** 110 ключей локализации (`ed_loc_patch.json`, включая Issue #84640) и 88 захардкоженных 3D-табло, статических HTML-заголовков SWF (`StyledText::ParseHtml`) и серверных строк (`ed_raw_patch.json`).
- **Переключение языка UI `RU ↔ EN` на лету:** работает в обе стороны через `ed_loc_en.bin` и `ed_loc_ru.bin` (применяется после выхода в главное меню, без перезапуска лаунчера).
- **Подсказки клавиш только на EN:** опция `Подсказки клавиш только EN` (`en_key_hints=1` в `ed_loc_config.ini`, включена по умолчанию) фиксирует латинские обозначения клавиш в HUD и меню управления независимо от активной раскладки Windows, не влияя на ввод текста в чате.
- **Фикс обрезания UI при высоком FOV:** компенсирует кривизну изогнутых панелей, не меняя мировой FOV.
- **Фикс инженера Bill Turner (Alioth):** восстанавливает расчёт дистанции и переход на карту галактики в русской локализации.
- **Встроенный оверлей (`F6`):** переключение всех опций в реальном времени, автодетект и выбор языка оверлея (`Auto / RU / EN`), управление подключёнными плагинами.
- **Модульная система плагинов (C-ABI v2 / единый SDK):** `DINPUT8.dll` автоматически подхватывает независимые плагины из `plugins\<папка_плагина>\*.dll` (или `plugins\*.dll`) и выводит их переключатели в оверлее `F6`. Конфиги плагина хранятся рядом с его DLL, поэтому для удаления достаточно удалить папку, а для полного отключения без загрузки — переименовать её в `<папка>.disabled`. Руководство по разработке на едином заголовке `cyrillic-hook/ed_plugin_sdk.h` находится в [docs/PLUGINS.md](docs/PLUGINS.md), стартовый шаблон — в [`plugin-template/`](plugin-template/).

### Сравнение шрифтов

<table>
  <tr>
    <th width="50%">Стандартный (<code>Hypatia Sans Pro</code>)</th>
    <th width="50%">EN-стиль (<code>ed_custom_fonts.gfx</code>)</th>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/font-hypatia.png"><img src="docs/images/font-hypatia.png" alt="Шрифт Hypatia Sans Pro" width="440"></a><br>
      <sub><a href="docs/images/font-hypatia.png">Открыть в полном размере</a></sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/font-en-style.png"><img src="docs/images/font-en-style.png" alt="Шрифт EN-стиль" width="440"></a><br>
      <sub><a href="docs/images/font-en-style.png">Открыть в полном размере</a></sub>
    </td>
  </tr>
</table>

## Состав файлов

Файлы кладутся в папку `Products\elite-dangerous-odyssey-64\` рядом с `EliteDangerous64.exe`.

| Файл | Статус | Назначение |
| :--- | :--- | :--- |
| `DINPUT8.dll` | Обязательный | Прокси-DLL со всеми хуками и оверлеем |
| `ed_loc_patch.json` | Обязательный | Точечные исправления ключей локализации (`:txt`) |
| `ed_raw_patch.json` | Обязательный | Перевод 3D-табло флотоносцев/поселений и серверных строк |
| `ed_custom_fonts.gfx` | Опциональный | Набор шрифтов в EN-стиле с кириллицей |
| `ed_loc_en.bin` | Опциональный | Словарь английского UI для переключения `RU → EN` на RU-клиенте |
| `ed_loc_ru.bin` | Опциональный | Словарь русского UI для переключения `EN → RU` на EN-клиенте |
| `plugins\<папка>\*.dll` | Опциональный | Плагины C-ABI v2 в отдельных папках (или напрямую `plugins\*.dll`, см. [docs/PLUGINS.md](docs/PLUGINS.md)) |

Совместимо с локальным `d3d11.dll` (EDHM UI и др.) и `xinput9_1_0.dll` (EDBF / Elite Dangerous Blackhole Fix и др.): `DINPUT8.dll` не конфликтует по имени и перехватывает `D3D11CreateDevice` через цепочку IAT поверх уже загруженных обёрток.

## Установка и удаление

1. Скопируйте нужные файлы из релиза (или `cyrillic-hook/`) в каталог игры:
   ```text
   <Steam>\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64\
   ```
   > При обновлении с `v1.0.0` удалите старый `XINPUT9_1_0.dll` от ED RU FIX (или замените его на `xinput9_1_0.dll` от EDBF).
2. Запустите игру в режиме **Окно без рамки (Borderless)** или **Оконный (Windowed)**, чтобы работал оверлей `F6`.
3. Для полного удаления удалите `DINPUT8.dll`, `ed_loc_*.json`, `ed_loc_*.bin`, `ed_raw_patch.json`, `ed_custom_fonts.gfx`, `ed_loc_config.ini` и `ed_cyrillic_font*.log`.

## Оверлей и настройки (`ed_loc_config.ini`)

- **Открыть / скрыть:** `F6` (оверлей перехватывает фокус клавиатуры, пока открыт; клавиши не утекают в игру).
- **Навигация:** `↑` / `↓` выбор пункта, `←` / `→` / `Enter` / `Space` переключение, `Esc` или клик снаружи закрывают окно. Окно можно перетаскивать за заголовок.
- **Смена горячей клавиши:** закройте игру, откройте `ed_loc_config.ini` рядом с `DINPUT8.dll` и измените `hotkey_vk=` на нужный виртуальный код клавиши Windows (например, `117` = `F6`, `118` = `F7`, `45` = `Insert`, `36` = `Home`).
- **Язык оверлея:** переключается прямо в меню (`Auto / RU / EN`) или через `overlay_lang=0|1|2` (`auto|ru|en`) в `ed_loc_config.ini`.
- **Отключение фикса шрифтов/квадратов:** пункт `Откл. фикс квадратов (рестарт)` (`disable_font_fix=1` в `ed_loc_config.ini`) полностью отключает подмену Scaleform-шрифтов после перезапуска игры, оставляя стоковые шрифты клиента.

## Диагностика и обновления игры

- При каждом запуске старый лог переименовывается в `ed_cyrillic_font.prev.log`, а текущий пишется в `ed_cyrillic_font.log` (лимит 512 КБ на сессию; краш-дампы `[CRASH]` пишутся всегда).
- В шапке `ed_cyrillic_font.log` фиксируются версия мода, git-хеш, версия `EliteDangerous64.exe` и список соседних прокси-DLL (`[init] Co-located proxy DLLs: d3d11.dll` и др.) для быстрой диагностики конфликтов с EDHM UI / ReShade.
- В оверлее всегда отображается счётчик хуков (`Хуки: 15/15`). Если после патча Elite Dangerous часть сигнатур перестала совпадать, выводится красное предупреждение `⚠ Хуки: X/15 (нужно обновление!)`.
- Для поиска оставшихся непереведённых сырых/3D-строк можно включить `debug_dump=1` в `ed_loc_config.ini`: уникальные непатченные ASCII-строки из `TextField` и `TextMesh` будут записываться в `ed_raw_dump.log`.
- Перед коммитом правок в JSON-патчах запустите `python cyrillic-hook\validate_patches.py` для проверки синтаксиса, дубликатов и лимитов буферов.

## Сборка из исходников

Требуется Visual Studio (MSVC x64) и Python 3 (для упаковки `.bin`):

```cmd
cd cyrillic-hook
build.bat
run_tests.bat
```

Для упаковки чистого релизного архива или деплоя всех runtime-файлов в папку игры:

```powershell
powershell -ExecutionPolicy Bypass -File cyrillic-hook\pack_release.ps1 -Deploy -Zip
```

Подробный технический разбор форматов, адресов и хуков находится в [agent.md](agent.md), руководство по разработке плагинов — в [docs/PLUGINS.md](docs/PLUGINS.md).
