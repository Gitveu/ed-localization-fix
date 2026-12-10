**Русский** | [English](agent.en.md)

# Разбор локализации и шрифтов `Elite Dangerous` (`4.4.2.1`)

**Билд:** `2026.10.23.334925` (`EliteDangerous64.exe`, версия `4.4.2.1`)  
**Каталог игры (пример):** `<Steam>\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64`  
**Репозиторий:** `ed-localization-fix`

---

## 1. Виртуальная файловая система `Win64` и хеширование путей

В каталоге `Win64` файлы разложены по 16 подпапкам `00`..`0f` с 40-символьными hex-именами и индексом целостности `Win64\data.ovx` (102 957 записей).

Логика преобразования виртуального пути в физический (`0x1406F4D60` → `0x140543970`):
1. Проверяется флаг хешированной ФС `byte [0x145F2C3D1]` (геттер `0x1406E5D30`).
2. Во входном пути (например, `Win64/Global/Localised/Russian/RU.ovl`) все `/` заменяются на `\`.
3. Путь делится по первому `\`:
   - префикс: `Win64`,
   - суффикс **вместе с ведущим `\`**: `\Global\Localised\Russian\RU.ovl`.
4. Суффикс приводится к нижнему регистру (`0x14054C6E0`): `\global\localised\russian\ru.ovl`.
5. От суффикса считается стандартный **SHA-1** (`0x140543970`: константы `0x67452301`, `0xEFCDAB89`, `0x98BADCFE`, `0x10325476`, `0xC3D2E1F0`) в нижнем регистре (40 hex-символов).
6. Итоговый путь на диске: `Win64\0<первый_символ_хеша>\<40_hex_символов>`.

---

## 2. Формат и расшифровка контейнера `FREA`

Загрузчик файлов (`0x1405710F3..0x140571A7B`):
1. Читает первые 6 байт файла (`0x1405712BD..0x14057130A`):
   - `[0..4)`: сигнатура `FREA` или `FREE`;
   - `[4..6)`: `uint16_le` индекс ключа в глобальной таблице `0x145F2A160` (количество ключей в `0x145F2A158`).
2. Таблица ключей инициализируется в `0x1401E4F34..0x1401E4F77`:
   - 1 запись по адресу `0x145E66030` (`len = 270` байт, DER-структура `RSAPublicKey`, **RSA-2048**, `e = 3`).
3. Из файла читается `RSA_size = 256` байт со смещения `6` и расшифровывается через `RSA_public_decrypt(..., RSA_PKCS1_PADDING)` (`0x144910520`).
4. После снятия PKCS#1 v1.5 padding получается **244-байтный блок**:
   - `[0..4)`: `uint32_le` — точный размер расшифрованного OVL-файла;
   - `[4..36)`: 32-байтный ключ **AES-256**, побайтово по-XOR-енный с 40-символьной строкой SHA-1 имени файла в нижнем регистре (`key[i] ^= sha1_hex[i % 40]`, `0x1405719DE..0x1405719F6`);
   - `[36..244)`: первые **208 байт** открытого OVL-файла (начинаются с `FRES\x08\x13\x00\x01`, Cobra OVL v19).
5. Остаток файла (`[262..]`) расшифровывается **AES-256-ECB** без padding (`EVP_aes_256_ecb`, NID `426`, `0x14563B2C0`), доклеивается к первым 208 байтам и обрезается до точного размера из `[0..4)`.
6. Ветка `0x140571A5D`: если файл не начинается с `FREA`/`FREE`, загрузчик трактует его как незашифрованный (`header_offset = 0`, размер берётся напрямую с диска).

---

## 3. Файлы локализации (`\global\localised\...`)

Все 6 языковых пакетов представляют собой Cobra OVL v19 (`FRES`) с единственным `STATIC`-архивом (сжатие `zlib`), содержащим ровно 2 типа ресурсов:
- `Project:ScaleformLanguageData:scaleformlanguagedata` (1 файл — `mainfonts`),
- `FGDK:Text:txt` (~179 тыс. локализованных строк в UTF-8: `uint32 len` + `utf8_bytes`).

| Язык | Виртуальный путь | Файл в `Win64` | Размер OVL (Б) | Строк `FGDK:Text:txt` | `mainfonts` → SWF-библиотека |
|---|---|---|---|---|---|
| **English (UK)** | `\global\localised\english\uk.ovl` | `02\21903df0cbbbfc40290cac095519f073d5567c0b` | 14 563 334 | 179 164 | `fonts_roman` |
| **Russian (RU)** | `\global\localised\russian\ru.ovl` | `04\4039d1b36ee5e4b1a2e6827932e4b5ae3419d7dc` | 15 576 667 | 178 945 | `fonts_cyrillic` |
| **French (FR)** | `\global\localised\french\fr.ovl` | `09\9f9d3f57133902a3e0259ba92d0a594aae0f94da` | 15 010 241 | 178 945 | `fonts_roman` |
| **German (DE)** | `\global\localised\german\de.ovl` | `0e\e17afb98babb140c03d46525310b9a6029f6aaeb` | 14 960 231 | 178 945 | `fonts_roman` |
| **Spanish (ES)** | `\global\localised\spanish\es.ovl` | `01\1c3c0045b6355ff822a5497d45af51a6347c4871` | 14 809 859 | 178 945 | `fonts_roman` |
| **Portuguese (BR)** | `\global\localised\portuguese\br.ovl` | `0c\cf5470a3402e4e3c5ea75bfcc8be0768766922cc` | 14 813 664 | 178 945 | `fonts_roman` |

### Маппинг шрифтов в `mainfonts.scaleformlanguagedata`
- **EN / FR / DE / ES / PT-BR (`fonts_roman`)**:
  - `$ParagraphFont`, `$BoldParagraphFont` → `Sintony`
  - `$TitleFont` → `Euro Caps`
  - `$NumeralFont` → `Telegrama Render`
- **RU (`fonts_cyrillic`)**:
  - `$ParagraphFont`, `$BoldParagraphFont`, `$TitleFont`, `$NumeralFont`, а также прямые переназначения `Euro Caps`, `Sintony`, `Telegrama Render` → **`Hypatia Sans Pro`**

---

## 4. Файлы шрифтов (`fonts_roman.gfx` и `fonts_cyrillic.gfx`)

Обе шрифтовые библиотеки находятся внутри **`\global\global.ovl`** (`Win64\09\95b6ccd26144a6d2d9d2b64d410b361f8d19dd58`, 22 101 354 Б) как ресурсы `FGDK:GFx4:gfx` в сжатом формате Scaleform **CFX v27** (8-байтный заголовок `CFX` + версия `0x1B` + `uint32_le uncomp_size` + `zlib`-поток стандартного SWF):

- **`fonts_roman.gfx`** (`hash=0x648cf40b`): 373 120 Б (CFX) → 757 768 Б (GFX / SWF)
- **`fonts_cyrillic.gfx`** (`hash=0x6504b249`): 161 487 Б (CFX) → 323 592 Б (GFX / SWF)

### Состав тегов `DefineFont3` и покрытие кириллицы (`U+0400–U+04FF`)

| Архив | `DefineFont3` | Всего глифов | Кириллица | Покрытие |
|---|---|---|---|---|
| `fonts_roman` | `Telegrama Render` (`id=1`) | 116 | **0** | Только латиница |
| `fonts_roman` | `Euro Caps` (`id=2`) | 283 | **24** | Только заглавные `ЁБГДЖЗИЙКЛОПУФЦЧШЩЪЫЬЭЮЯ` (нет `АВЕКМНОРСТХ` и ни одной строчной) |
| `fonts_roman` | `Sintony Bold` (`id=3`) | 272 | **24** | Только заглавные `ЁБГДЖЗИЙКЛОПУФЦЧШЩЪЫЬЭЮЯ` |
| `fonts_roman` | `Sintony` (`id=4`) | 272 | **24** | Только заглавные `ЁБГДЖЗИЙКЛОПУФЦЧШЩЪЫЬЭЮЯ` |
| `fonts_roman` | `Arial` (`id=5`, `id=7`) | 2 137 | **207** | Полная кириллица (заглавные + строчные), но не привязана к UI-слотам |
| `fonts_cyrillic` | `Hypatia Sans Pro` (`id=1`) | 1 060 | **135** | Полная кириллица + латиница |

**Вывод:** при активной английской (или любой другой латинской) локали UI использует `Sintony`, `Euro Caps` и `Telegrama Render` из `fonts_roman.gfx`, в которых отсутствует строчная кириллица и треть заглавных букв, из-за чего кириллический текст рендерится заглушками-квадратами (`Missing glyph`).

---

## 5. Ограничения модификации файлов в установленном клиенте

Несмотря на то, что форматы `FREA`, Cobra OVL v19 (`FRES`) и Scaleform `CFX`/`GFX` полностью разобраны:
1. **Невозможно переподписать `FREA`**: первые 256 байт зашифрованы приватным ключом RSA-2048 Frontier; в клиенте хранится только публичный ключ (`0x145E66030`).
2. **Контроль целостности `Win64\data.ovx`**: каждая строка `data.ovx` хранит 40-символьный SHA-1 имени файла и 128-символьный (512-битный) хеш **Keccak/SHA3-512** содержимого (`0x140A92780..0x140A9290C`). Проверка выполняется на старте и в фоне подсистемой `HackerChaff` / `HCOI` (`0x1428BAE60`: `stage=startup&file=data.ovx`, `stage=startup&file=%s`, `stage=background&file=%s`).
3. Подмена `global.ovl` или `uk.ovl` на диске приведёт к ошибке валидации файлов в лаунчере/клиенте и несёт риск санкций в онлайн-игре.

---

## 6. Распакованные артефакты и скрипты

Корень репозитория `ed-localization-fix`:

- `extracted/` — извлечённые словари локализации (`ключ → UTF-8 текст`):
  - `extracted/english_uk.json` (179 164 строки)
  - `extracted/russian_ru.json` (178 945 строк)
- `cyrillic-hook/` — исходники и ассеты прокси-DLL `DINPUT8.dll` (`dinput8.cpp`, `dinput8.def`, `ed_loc_core.h`, `ed_plugin_api.h`, `ed_plugin_loader.h`, `ed_plugin_sdk.h`, `ed_hook_util.h`, `version.h`/`version.rc`), unit-тесты (`test_loc_core.cpp`, `test_plugin_loader.cpp`, `run_tests.bat`), скрипты сборки/упаковки (`build.bat`, `pack_release.ps1`, `validate_patches.py`, `pack_loc_bin.py`) и рантайм-ассеты (`ed_loc_patch.json`, `ed_raw_patch.json`, `ed_custom_fonts.gfx`, `ed_loc_en.bin`, `ed_loc_ru.bin`).
- `plugin-template/` — стартовый шаблон для сторонних плагинов (`ed_plugin_example.cpp`, `build_plugin.bat`) на едином заголовке `ed_plugin_sdk.h`.
- `docs/PLUGINS.md` — руководство разработчика плагинов (SDK `edsdk::`, жизненный цикл, C-ABI v2).
- Локальные (не коммитятся, в `.gitignore`):
  - `ovl/` — расшифрованные `FRES` OVL-архивы (`global.ovl`, `english_uk.ovl`, `russian_ru.ovl`, и др.)
  - `fonts/` — извлечённые `fonts_roman.*` / `fonts_cyrillic.*` (`.gfx`, `.swf`)
  - `tools/`, `terminal.rdc` — Python-скрипты реверса, архив RenderDoc и захваченный кадр 3D-терминала

---

## 7. Детальный разбор `MainFonts` и Scaleform `FontLib` / `FontMap`

### Структуры `ScaleformLanguageData` (`0x14453E910`)

```c
struct FontMapEntry {            // размер 0x18 байт
    const char* alias;           // +0x00 (например, "$ParagraphFont", "$TitleFont")
    const char* target;          // +0x08 (например, "Sintony", "Euro Caps", "Hypatia Sans Pro")
    uint16_t    flags;           // +0x10 (GFx::FontMap::MapFontFlags: 0x0 = Normal/Original, 0x2 = Bold)
    uint8_t     pad[6];
};

struct ScaleformLanguageData {
    const char**  font_libs;     // +0x00 массив имён GFX-библиотек (из global.ovl)
    uint32_t      num_font_libs; // +0x08 (1 для EN и RU)
    uint32_t      pad0;
    FontMapEntry* font_maps;     // +0x10 массив маппингов
    uint32_t      num_font_maps; // +0x18 (4 для EN, 7 для RU)
    uint32_t      pad1;
};
```

### Точные таблицы из `uk.ovl` и `ru.ovl`

- **`english_uk.ovl` (`num_font_libs = 1`, `num_font_maps = 4`)**:
  - `font_libs[0]` = `"fonts_roman"`
  - `font_maps`:
    - `$ParagraphFont` → `"Sintony"` (`flags = 0x0`)
    - `$BoldParagraphFont` → `"Sintony"` (`flags = 0x2`, Bold)
    - `$TitleFont` → `"Euro Caps"` (`flags = 0x0`)
    - `$NumeralFont` → `"Telegrama Render"` (`flags = 0x0`)
- **`russian_ru.ovl` (`num_font_libs = 1`, `num_font_maps = 7`)**:
  - `font_libs[0]` = `"fonts_cyrillic"`
  - `font_maps`: `$ParagraphFont`, `$BoldParagraphFont`, `$TitleFont`, `$NumeralFont`, `Euro Caps`, `Sintony`, `Telegrama Render` → все на `"Hypatia Sans Pro"` (`flags = 0x0`)

### Внутренние вызовы Scaleform GFx4

1. **`RegisterScaleformLanguageData(ScaleformLanguageData* data)` (`0x14453E910`)**:
   - Вызывается один раз из `LoadMainFonts` (`0x144568B50`, после `ResetFontLib` `0x140774940`).
   - Цикл 1: для каждого `font_libs[i]` вызывает `AddFontLib(GetGFxManager(), font_libs[i])` (`0x140761500`).
   - Цикл 2: для каждого `font_maps[i]` вызывает `MapFont(GetGFxManager(), alias, target, flags)` (`0x140761340`).
2. **`AddFontLib(GFxManager* mgr, const char* name)` (`0x140761500`)**:
   - Загружает `FGDK:GFx4:gfx` из `global.ovl` по имени (`0x1407707C0(mgr->loader /* +0x88 */, name, 0)`).
   - Сохраняет объект в RB-дерево (`mgr + 0xA0`).
   - Берёт `State_FontLib` (`edx = 0x14`) и регистрирует шрифты вызовом **`GFx::FontLib::AddFontsFrom(fontLib, movieDef, pin=true)`** (`0x140283AC0`).
3. **`MapFont(GFxManager* mgr, const char* alias, const char* target, uint16_t flags)` (`0x140761340`)**:
   - Дедуплицирует `alias` в массиве `mgr->mapped_fonts` (`+0xD8`, count `+0xD0`).
   - Вызывает **`GFx::FontMap::MapFont(fontMap /* [loader+0x20] */, alias, target, flags, scaleFactor=1.0f, overridable=0.0f)`** (`0x14030BF40`).

### Почему встроенный `Arial` не работает как fallback и какие есть варианты для кириллицы в EN UI

`GFx::FontMap::MapFont` в Scaleform GFx4 работает строго **1-к-1** (один `alias` → один `target`-шрифт, без цепочки fallback-шрифтов по отсутствующим глифам), а `GFx::FontProvider` в клиенте не установлен (`"FontProvider not installed."`). Поэтому `Arial` (207 кириллических глифов) внутри `fonts_roman.gfx` никогда не подхватывается для слотов `$ParagraphFont` / `$TitleFont` / `$NumeralFont`.

Отсюда два чистых рантайм-варианта (без модификации файлов на диске):
1. **Быстрый вариант (нативные ассеты из `global.ovl`, без кастомных SWF):**
   - На перехвате `0x14453E910` (`RegisterScaleformLanguageData`) при английской локали передать конфигурацию из `ru.ovl`: загрузить `AddFontLib(mgr, "fonts_cyrillic")` и замапить все слоты на `"Hypatia Sans Pro"`.
   - Плюс: 0 внешних шрифтовых файлов, `Hypatia Sans Pro` содержит и полную латиницу (95), и полную кириллицу (135).
   - Минус: английский UI будет рендериться шрифтом `Hypatia Sans Pro` вместо `Euro Caps` / `Sintony` / `Telegrama Render`.
2. **Точный вариант (сохранить фирменные английские шрифты + добавить кириллицу):**
   - Расширить `DefineFont3`-теги в `fonts_roman.swf` (`Euro Caps`, `Sintony`, `Sintony Bold`, `Telegrama Render`) недостающими кириллическими глифами и перепаковать в `CFX` v27.
   - В рантайме подставить расширенный `fonts_roman.gfx` при загрузке библиотеки `0x140761500` / `0x140283AC0` (`GFx::FontLib::AddFontsFrom`).
   - Плюс: латиница остаётся в оригинальных `Euro Caps` / `Sintony` / `Telegrama Render`, а кириллица отображается без квадратов.

---

## 8. Автономный C++ прокси-хук (`DINPUT8.dll`)

Каталог: `cyrillic-hook/`

- `dinput8.cpp` — исходный код прокси-DLL (**C++20**, только Win32 API, статический рантайм `/MT`).
- `dinput8.def` — экспорты с точными ординалами `System32\dinput8.dll` (`@1..@6`: `DirectInput8Create`, `DllCanUnloadNow`, `DllGetClassObject`, `DllRegisterServer`, `DllUnregisterServer`, `GetdfDIJoystick`).
- `build.bat` — сборка через MSVC x64 (`/std:c++20 /O2 /MT /LD /EHsc /W4`).
- `pack_loc_bin.py` — утилита упаковки большого JSON-словаря локализации в быстрый бинарный формат `ed_loc_base.bin` (`EDLP` v1).
- `ed_loc_patch.json` — активные точечные исправления ключей `FGDK:Text:txt`.
- `ed_raw_patch.json` — точечные замены сырых/серверных строк в Scaleform `TextField`.
- `DINPUT8.dll` — скомпилированная x64 DLL (выбрана вместо `XINPUT9_1_0.dll` начиная с `v1.1.0` для совместимости с `EDBF` / `EDUP`).

### Состав перехватов (все 5 хуков работают по AOB/IAT без жёстких RVA)
1. **`RegisterScaleformLanguageData`** (`0x14453E910`, однократный с авто-восстановлением пролога) — подменяет `ScaleformLanguageData` на русскую конфигурацию (`fonts_cyrillic` + 8 маппингов на `Hypatia Sans Pro`, включая `Sintony Bold`).
2. **`GFx::FontManager::CreateFontHandle`** (`0x1402ABCF0`) — перенаправляет все текстовые запросы Scaleform (кроме иконочных/символьных шрифтов) на `Hypatia Sans Pro`.
3. **`GFx::LoadProcess::AddFontDataResource`** (`0x140246E80`) — захватывает `Render::Font*` для `Hypatia Sans Pro` из `fonts_cyrillic.gfx` и подменяет встроенные `DefineFont2/3` (`Euro Caps`, `Sintony`, `Telegrama Render`, `Arial`) внутри отдельных `.gfx`-модулей.
4. **`OverlayResourceDomain::Find`** (`0x1406F43A0`) — перехватывает:
   - все запросы `:txt` (zero-allocation поиск в слоистом словаре `ed_loc_base.bin`/`ed_loc_base.json` + `ed_loc_patch.json`),
   - ресурс `DefaultExtendedCharacterSet:kerning` (добавление `П` и `Ь`, правка кернинга кириллицы для 3D-текста).
5. **`TextField::textSet` / `htmlTextSet`** (`0x1404A5B20` / `0x1404A6A00`, поиск через таблицу свойств в `.rdata`) — zero-allocation замена сырых/серверных строк из `ed_raw_patch.json`.
6. **3D `TextMesh` (`d3d11.dll!D3D11CreateDevice` IAT → `ID3D11Device::CreateTexture2D` vtbl[5] + таблицы `0x145f9d2e0` / `0x145f9d3e0`)** — добавляет нативный глиф `Ь` в 3D-атласы `Euro Caps` (`1024×2048 BC4_UNORM`) и маппинг `Ь`/`ь` → `0xCB` → ячейка `85`.

### Установка и удаление
- **Установка:** скопировать `cyrillic-hook/DINPUT8.dll`, `cyrillic-hook/ed_loc_patch.json` и `cyrillic-hook/ed_raw_patch.json` (и при желании `ed_loc_base.bin`) в папку `elite-dangerous-odyssey-64/` рядом с `EliteDangerous64.exe`.
- **Совместимость с локальным `d3d11.dll`:** полная — `DINPUT8.dll` не линкуется с `d3d11.dll`, перехватывает `D3D11CreateDevice` через IAT `EliteDangerous64.exe` и встаёт в цепочку `vtbl[5]` поверх уже созданного обёрткой девайса.
- **Лог:** `ed_cyrillic_font.log` рядом с `DINPUT8.dll`.
- **Удаление:** удалить `DINPUT8.dll`, `ed_loc_*.json`/`.bin`, `ed_raw_patch.json` и `ed_cyrillic_font.log` из папки игры.

---

## 9. Патч-система локализации (`LocArena`, C++20 zero-alloc, слои `ed_loc_base.bin` + `ed_loc_patch.json`)

### Как движок резолвит `FGDK:Text:txt`
Все вызовы локализации (включая Scaleform `0x14076E420`, диалоги `0x1401F2D63`, UI/Кодекс/миссии) добавляют суффикс `:txt` через дескриптор `[0x145F2D218]` и вызывают `AcquireResource` (`0x1406D5030`) → **`OverlayResourceDomain::Find`** (`0x1406F43A0`):
- Сигнатура: `ResourceEntry* Find(void* domain, CobraString** namePtr, uint32_t hash)`
- Возвращает `ResourceEntry*`, где `[entry + 8]` (`data_ptr`, младшие 2 бита — флаги статуса, `0` = загружено) указывает прямо в `STATIC`-пул на структуру `Text`:
  ```c
  struct Text {
      uint32_t len;    // длина UTF-8 в байтах
      char     utf8[]; // UTF-8 строка + '\0'
  };
  ```

### Оптимизации под полный перевод (до 178 945+ строк)
1. **Единая арена `LocArena` (8-байтное выравнивание):** все ключи и структуры `PatchedText` аллоцируются подряд в крупных чанках (1 МБ+) вместо сотен тысяч мелких `malloc`. Выравнивание по 8 байт гарантирует `data_ptr & 3 == 0`.
2. **Zero-allocation поиск (`C++20` transparent lookup):** `g_LocPatches` использует `std::string_view` в качестве ключа (указывает прямо в `LocArena`) + `TransparentStrHash` / `TransparentStrEq`. При поиске в `Hook_OverlayResourceDomainFind` и `CallTextSetterWithPatch` выполняется **0 heap-аллокаций**.
3. **Слоистая загрузка и бинарный формат `EDLP` v1:**
   - Слой 1 (опционально): `ed_loc_base.bin` (заголовок `"EDLP"`, `uint32 version=1`, `uint32 count`, далее записи `uint16 keyLen`, `uint32 valLen`, `key`, `val` — грузит 178k строк за ~20–40 мс) или fallback `ed_loc_base.json`.
   - Слой 2 (поверх): `ed_loc_patch.json` — переопределяет любые совпадающие ключи из базового слоя.
   - Упаковка JSON → `.bin`: `python pack_loc_bin.py full_ru.json ed_loc_base.bin`.

---

## 10. Фикс квадратов на всех UI-экранах (`#01..#33`) и бага `Ь → Й` (`#04/#05`)

### Найденные причины в `fonts_roman.gfx` и `russian_ru.ovl`
1. **Причина `#04` (`НОСИТЕЛЙ-БАЗА`) и `#05` (`КОСМОВЕРФЙ`):**
   - В словаре `russian_ru.json` обе строки правильные (`Носитель-база`, `Космоверфь`).
   - В `fonts_roman.gfx` внутри `DefineFont3` для **`Euro Caps`** глифы `Й` (`U+0419`) и `Ь` (`U+042C`) имеют **идентичный 34-байтный контур** (буква `Ь` физически нарисована как `Й`!), а в `Sintony` и `Sintony Bold` оба глифа пустые (2 байта).
   - В `fonts_cyrillic.gfx` (`Hypatia Sans Pro`) глифы `Й` (243 Б) и `Ь` (167 Б) полностью корректны.
2. **Причина квадратов на отдельных экранах (`#01, #02, #06, #09–#16, #19, #21, #26, #29, #33`):**
   - В `russian_ru.ovl` в таблице `FontMap` (7 записей) забыт **`Sintony Bold`** (присутствует в `global.ovl`) и не перехватываются локальные `DefineFont3`, зашитые прямо внутрь отдельных SWF-модулей UI (Station Services, Shipyard, Powerplay, Construction, On-foot Inventory, Tech Broker, Mining Rigs).

### Решение (хук #3 в `DINPUT8.dll`)
- В `g_CyrillicFontMaps` добавлен `"Sintony Bold" → "Hypatia Sans Pro"`.
- Добавлен хук на **`GFx::FontManager::CreateFontHandle`** (`0x1402ABCF0`, уникальная AOB-сигнатура в `.text`, 15-байтный пролог):
  - Любое обращение UI-экрана к текстовому шрифту (кроме иконочных/символьных шрифтов с `icon`/`symbol`/`glyph`/`wingding`/`webding`/`dingbat`/`button` в имени) перенаправляется на **`"Hypatia Sans Pro"`** ДО проверки локальных `DefineFont3` внутри SWF.
  - В результате `CreateFontHandle` обходит сломанные локальные шрифты SWF-модулей (включая `Euro Caps` с багом `Ь → Й` и незамапленный `Sintony Bold`) и гарантированно берёт `Hypatia Sans Pro` из `FontLib` (`fonts_cyrillic.gfx`).
  - Каждое уникальное имя запрошенного шрифта однократно логируется в `ed_cyrillic_font.log` (`[fontmgr] CreateFontHandle(...)`).

---

## 11. Перехват сырых/серверных строк (`ed_raw_patch.json` + хук `TextField::textSet` / `htmlTextSet`)

Для строк, приходящих напрямую с сервера без ключа локализации (например, `"Mysterious Stranger"` в Inbox и `"Stronghold Carrier"` в Navigation):
- При наличии файла **`ed_raw_patch.json`** рядом с `DINPUT8.dll` автоматически находятся AS3-сеттеры `TextField::textSet` (`0x1404A5B20`) и `TextField::htmlTextSet` (`0x1404A6A00`) через таблицу свойств `TextField` в `.rdata` (`0x144E193C0`, без жёстких RVA).
- При точном совпадении UTF-8 строки (`ASStringNode`) подставляется временный стек-объект `AS3Value` / `ASStringNode` (`RefCount = 0x40000000`) с переведённой строкой из `ed_raw_patch.json`.
- По умолчанию в `ed_raw_patch.json` добавлены:
  - `"Mysterious Stranger"` → `"Таинственный Незнакомец"` (#22)
  - `"Stronghold Carrier"` → `"Носитель-база"` (#23)

---

## 12. 3D-рендерер `TextMesh` (экраны терминалов Odyssey: `КОСМОВЕРФЬ` и кернинг)

Захват кадра RenderDoc (`terminal.rdc`, портативный RenderDoc v1.47 в `tools/renderdoc/`) показал, что 3D-экраны ожидания терминалов конкорса (`[RWBS] MOTOMOTYA`, `КОСМОВЕРФЬ`, `УПРАВЛЕНИЕ КОРАБЛЕМ-НОСИТЕЛЕМ`) рисуются **не Scaleform**, а 3D-рендерером Cobra **`TextMesh`** (`TEXTCOLOUR` InputLayout, `ID3D11Device::CreateTexture2D` с 12 mip-уровнями).

### Архитектура `TextMesh` (`EliteDangerous64.exe` 4.4.2.1)
- **Шрифтовые атласы (2 текстуры `1024×2048`, `MipLevels = 12`, `DXGI_FORMAT_BC4_UNORM` = 80, сетка `8×16` ячеек по `128×128` px):**
  - чистый `Euro Caps` (`tex#3481` в `terminal.rdc`) и поцарапанный `Euro Caps` (`tex#3449`).
  - Все глифы в ячейках **выровнены по правому краю** (`maxX ≈ 124`, `rightPad ≈ 3–4` px).
  - Кириллица занимает строки 8–10 (ячейки `64..84`: `Б Г Д Ё Ж З И Й К Л П У Ф Ц Ч Ш Щ Ы Э Ю Я`). **Ячейки `85..87` и `96..127` пустые** — глифы `Ь` и `Ъ` никогда не были нарисованы в атласах.
- **Таблица UTF-8 → однобайтовый код (`0x145f9d3e0`, 128 слотов по 4 байта `{ uint16 utf8_be; uint8 mapped; uint8 pad; }`, счётчик `uint32` по `+0x300` = `0x145f9d6e0`, заполняется в `0x1427f89c0`, читается энкодером `0x142881240`):**
  - Содержит 74 записи (кириллица `0xAE..0xC2` + латинские совпадения `А→A`, `В→B`, `Е→E`, `М→M`, `Н→H`, `О→O`, `Р→P`, `С→C`, `Т→T`, `Х→X`).
  - Символы `Ь`/`ь` (`0xD0AC`/`0xD18C`) и `Ъ`/`ъ` пропущены, из-за чего энкодер падал в fallback-таблицу `0x145f9d5e0[0xD0]` → `0xB5` (`Й`).
- **Таблица код → ячейка атласа (`0x145f9d2e0`, 256 байт, заполняется в `0x1427f1c60`, используется в `0x142820e80` и `0x142827aa0`):**
  - Код `0xCB` свободен (`0xFF`).
- **Кернинг (`DefaultExtendedCharacterSet:kerning`, загружается через `OverlayResourceDomain::Find` → `0x142812170`, читается в `GetKerning` `0x142841ee0`):**
  - Структура ресурса: `float defaultKerning (-0.15f)`, `KerningEntry* entries (248)`, `uint32 entryCount`, `WidthEntry* widths (47)`, `uint32 widthCount`, `uint32 isExtended`.
  - Так как глифы выровнены по правому краю, кернинг компенсирует левый пустой отступ (`leftPad = minX`).
  - В стоковом ресурсе **отсутствует буква `П`** (отступ перед ней был `0.00` вместо `-0.17` → дыра `У ПРАВЛЕНИЕ`), а узкой букве **`Б`** (`leftPad = 70` px) задано `-0.10` вместо `-0.24` (→ дыра `КОРА БЛЕМ`).

### Реализация фикса в `DINPUT8.dll`
1. **Таблицы `TextMesh` (`PatchTextMeshTablesOnce`, вызывается лениво после CRT-инициализации EXE):**
   - Адреса `0x145f9d2e0` и `0x145f9d3e0` находятся по уникальным AOB с RIP-смещениями.
   - Записывается `charToCell[0xCB] = 85` и дописываются 2 записи в `utf8ToByte` (`0xD0AC → 0xCB`, `0xD18C → 0xCB`, счётчик `74 → 76`).
2. **Инъекция нативного глифа `Ь` в BC4-атласы (`Hook_D3D11CreateDevice` IAT → `Hook_CreateTexture2D` vtbl[5]):**
   - Проверка `1024×2048`, `DXGI_FORMAT_BC4_UNORM (80)`, `ArraySize == 1` + декодирование реального максимума пикселей (`Bc4BlockMaxPixel`, т.к. пустые чёрные BC4-блоки закодированы как `r0=255, r1=0` с индексами `1`):
     - в ячейке `81` (`Ы`) оба вертикальных штриха (`bx+13` и `bx+28`) яркие (`>= 180`),
     - в ячейке `85` пиксели пустые (`<= 16`).
   - В ячейке `81` (`Ы`) часть `Ь` лежит строго на границе 4×4 BC4-блоков (`bx = 12..26`, правая граница `x = 104`), поэтому выполняется прямой `memcpy` BC4-блоков со сдвигом `+5` блоков (`bx = 17..31`, `maxX = 124`, идеально вправо) по mip-уровням `0..4` без перекодирования и с сохранением царапин на поцарапанном атласе.
3. **Патч `DefaultExtendedCharacterSet:kerning` (в `Hook_OverlayResourceDomainFind`):**
   - Копирует 248 записей в статический буфер `g_PatchedKerning`, добавляет **`П` (`-0.17f`)** и **`Ь` (`-0.24f`)** (`248 → 250`) и подправляет кернинг узких кириллических букв (`Б: -0.24`, `З: -0.23`, `К: -0.24`, `Ч: -0.22`, `Э: -0.21`, `Я: -0.21`).

---

## 13. Активные текстовые фиксы (`ed_loc_patch.json` и `ed_raw_patch.json`)

- **`ed_loc_patch.json` (12 ключей):**
  - 11 исправлений из Frontier Issue #84640 (`target_panel_drill_controls`, `target_panel_humanrecovery_controls`, `trade_cargo_panel_cap_label`, `info_frameshift_slowed_mass`, `info_merits_earned_short`, `mission_tipoff`, `operations_merccoins_weeklycap`, `operations_reward_merccoins_weeklycap`, `death_allowance`, `info_prejump_fuelstar_primary`, `mediumtransport01_ppjerome_tail1_name`),
  - `module_category_experimentalweaponstabiliser` → `"Стабилизаторы оружия"` (фикс обрезки стоковой 39-символьной строки `"Стабилизаторы экспериментального оружия"` в заголовке карточки снаряжения).
- **`ed_raw_patch.json` (85 строк):**
  - Серверные строки Scaleform (`"Mysterious Stranger"` → `"Таинственный Незнакомец"`, `"Stronghold Carrier"` → `"Носитель-база"`),
  - Захардкоженные английские 3D-табло и вывески (`Hook_TextMeshEncode` `0x142881240`): фазы прыжка флотоносца (`CARRIER JUMP INITIATED`, `PHASE 1..8`, `JUMP NOMINAL`, статусы служб), таблички помещений флотоносца и поселений (`COMMAND DECK` → `КОМ. ПАЛУБА`, `SERVER ROOM A/B/C`, `CONTROL ROOM`, `DEPOT`, `UTILITY`, `BREAKER ROOM A/B`, `Operations` → `Операция` и др.).

---

## 14. Интерактивный оверлей (`F6`) и фикс UI при высоком FOV (`0x1445e74d0`)

### Оверлей (`ed_loc_config.ini`)
- Отдельное Win32 layered-окно (`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED`), показывается **только поверх активного окна `EliteDangerous64.exe`**, по умолчанию скрыто.
- Горячая клавиша **`F6`** (настраивается `hotkey_vk=` в `ed_loc_config.ini`) открывает оверлей и **эксклюзивно перехватывает фокус клавиатуры** (`SetForegroundWindow`/`SetFocus`), блокируя утечку клавиш в игру. Навигация: `↑`/`↓` выбор, `←`/`→`/`Enter`/`Space` переключение, `Esc`/`F6`/клик снаружи — закрытие и возврат фокуса в игру.
- Переключатели в реальном времени:
  - `Патч локализации (:txt)` — мгновенно подменяет/возвращает `ResourceEntry::data_ptr` через `g_TrackedEntries`.
  - `3D-табло и сырые строки` — вкл/выкл `ed_raw_patch.json`.
  - `Только для RU-клиента (авто)` — автодетект `fonts_cyrillic` vs `fonts_roman` в `RegisterScaleformLanguageData`.
  - `Фикс UI при высоком FOV` — вкл/выкл компенсацию кривизны UI-панелей (`ui_fov_fix=1`, `ui_fov_curve=0.150`).
  - `Обновить JSON` — горячая перезагрузка `ed_loc_patch.json` и `ed_raw_patch.json` без перезапуска игры.

### Фикс обрезания UI при кастомном FOV (`75°` корабль / `110°` пешком)
- **Причина:** функция **`ComputeUiFovOffsetMatrix`** (`0x1445e74d0`, вызывается из `0x1445575ab` и `0x1447cb51c`) двигает 3D/Scaleform UI-панели вперёд к камере по центру $d = 1.10$:
  $$dz = d \cdot \left(\frac{\tan(56.249^\circ / 2)}{\tan(\text{FOV} / 2)} - 1\right)$$
  У изогнутых (вогнутых) панелей (`Outfitting`, `Notifications`, `HUD`) края выгнуты вперёд к камере ($z_{\text{edge}} = d - \Delta z$, $\Delta z \approx 0.15$). При кастомном `FOV > 60°` сдвиг по $d$ придвигает изогнутые края слишком близко и они улетают за край экрана.
- **Решение (`Hook_UiFovOffsetMatrix` + `Hook_UiPanelInitSurface` `0x1444e8510` + `Hook_UiPanelPostInit` `0x1445343c0`, все по AOB):**
  - Плоские панели (`MainMenu`, `MainMenuIntro`, `FrontEnd`, `MapUI`) помечаются в младших 4 битах мантиссы `dist` (`[panelObj + 0x730]`, тег `0xA`) → **0% сдвига**.
  - Изогнутые панели получают компенсацию края `delta = (-dzOrig) * (g_UiCurveDeltaZ / d)` с ограничением `10%` от `zOrig` (`g_UiCurveDeltaZ = 0.15f`, регулируется в реальном времени в `F6`-оверлее `‹ 0.15 ›`, сохраняется как `ui_fov_curve=`). Мировая камера остаётся полностью нетронутой.

---

## 15. Кастомный EN-стиль шрифтов с полной кириллицей (`ed_custom_fonts.gfx`)

Каталог сборки: `cyrillic-hook/build_custom_font_gfx.py` (зависимость: `fontTools`; исходные TTF в `fonts/ttf/`: `Jura-VF.ttf`, `Play-Regular.ttf`, `Play-Bold.ttf`).

### Как устроен `ed_custom_fonts.gfx` (Scaleform CFX v27, ~126 КБ)
- Берёт оригинальные теги заголовка (`Tag 1000/69/9/86`), `DoABC` (`Tag 82`) и `SymbolClass` (`Tag 76`: `$ParagraphFont`, `$BoldParagraphFont`, `$TitleFont`, `$NumeralFont`) из `fonts_roman.gfx`.
- Сохраняет **100% оригинальную латиницу и цифры** и дописывает 73 кириллических глифа (`А–Я`, `а–я`, `Ёё`, `№ « » – — … NBSP`) прямо в нативные векторные контуры SWF `DefineFont3` (`Tag 75`):
  - **`Telegrama Render` (`id=1`, `$NumeralFont`)**: оригинальные цифры/HUD + `Jura` (`wght=520`, `scale_y=1.08`, `mono_advance=13660`).
  - **`Euro Caps` (`id=2`, `$TitleFont`)**: оригинальная латиница + `Jura` (`wght=580`, `scale_y=0.86`, `scale_x=0.83`, `uppercase_only=True`) — точное совпадение высоты прописных (`11700`) и толщины штриха с `Euro Caps`, плюс компактная ширина, чтобы русские вкладки и заголовки (`ОГНЕВЫЕ ГРУППЫ`, `ПРИОРИТЕТ`) не обрезались.
  - **`Sintony Bold` (`id=3`, `$BoldParagraphFont`)**: оригинальная латиница + `Play Bold` (`scale=0.94`).
  - **`Sintony` (`id=4`, `$ParagraphFont`)**: оригинальная латиница + `Play Regular` (`scale=0.96`).
  - **`Hypatia Sans Pro` (`id=5`)**: безопасный fallback на базе `Sintony`.
- **Важно про рантайм-подмену (`Hook_OverlayResourceDomainFind`):** деструктор `GFxMemoryFile` (`0x14076097A`) вызывает внутренний `Cobra::Free(ptr@+0x0)` после парсинга `fonts_cyrillic:gfx`. Поэтому указатель `ptr@+0x0` **нельзя** менять на буфер DLL — `ed_custom_fonts.gfx` (~126 КБ) копируется **`memcpy` in-place** поверх родного буфера Cobra (`161 487` Б) с обновлением только `size@+0x8`.
- Переключатель в `F6`-оверлее: **`Шрифт EN-стиль (рестарт)`** (`custom_fonts=0` по умолчанию в `ed_loc_config.ini`; при расхождении с активным состоянием показывается `(рестарт*)`, при отсутствии файла — `(нет файла)`).
- Полное отключение подмены Scaleform-шрифтов: **`Откл. фикс квадратов (рестарт)`** (`disable_font_fix=0|1` в `ed_loc_config.ini`) — пропускает подмену в `RegisterScaleformLanguageData`, `CreateFontHandle`, `AddFontDataResource` и `LoadCustomFontGfx`, сохраняя стоковые шрифты клиента и автодетект языка.

---

## 16. Переключение языка UI `RU ↔ EN` без перезапуска (`ed_loc_en.bin` / `ed_loc_ru.bin`)

- Симметричное переключение через упакованные словари формата `EDLP` v1:
  - `ed_loc_en.bin` (`179 164` строк из `extracted/english_uk.json`, ~19 МБ) — для переключения `RU → EN` на RU-клиенте.
  - `ed_loc_ru.bin` (`178 945` строк из `extracted/russian_ru.json`, ~26.8 МБ) — для переключения `EN → RU` на EN-клиенте (поверх накладываются `ed_loc_patch.json` и `ed_raw_patch.json`).
- В `F6`-оверлее строка **`Язык UI (релог): ‹ RU › / ‹ EN ›`** (`ui_lang_en=0/1`, по умолчанию синхронизируется с языком клиента):
  - Лениво загружает нужный `.bin` через общий `LoadEdlpPackLocked()` (`EnsureEnPackLoaded()` / `EnsureRuPackLoaded()`). При отсутствии нужного файла строка помечается `(нет .bin)`.
  - Мгновенно переписывает `ResourceEntry::data_ptr` у всех отслеженных `:txt`-ресурсов в `g_TrackedEntries`; после релога в Главное меню весь UI полностью перерисовывается на выбранном языке.
  - **Оптимизация горячего пути (`Hook_OverlayResourceDomainFind`):** быстрый путь проверки `g_TrackedEntries` использует `AcquireSRWLockShared` (параллельные чтения без блокировок) с `reserve(4096)` на старте и одноразовыми флагами `s_SwappedGfx` / `s_KerningDone`.

---

## 17. Версионирование, диагностика, сопровождение и прочие фиксы

- **Единая версия (`cyrillic-hook/version.h` + `version.rc`):**
  - Встраивается в PE `VS_VERSION_INFO` (`DINPUT8.dll`), заголовок оверлея (`ED RU FIX v1.2.1`), шапку `ed_cyrillic_font.log` (вместе с git-хешем из `build.bat` и версией `EliteDangerous64.exe` из `RT_VERSION`), `config_version=1` в `ed_loc_config.ini` и имя архива `pack_release.ps1` (`ed-ru-fix-v<ver>-ed<game>.zip`).
- **Диагностика и логи (`ed_cyrillic_font.log` / `ed_cyrillic_font.prev.log`):**
  - Ротация на старте (`RotateLogFile()`), потокобезопасность (`g_LogLock` / `SRWLOCK`), лимит `512 КБ` за сессию (с пропуском `[CRASH]` сверх лимита).
  - В шапке лога фиксируются соседние прокси-DLL (`LogColocatedProxyDlls()`: `d3d11.dll`, `dxgi.dll`, `d3d10.dll`, `d3d9.dll`, `version.dll`, `winmm.dll`, `opengl32.dll`, `dinput8.dll`, `ReShade64.dll` → `[init] Co-located proxy DLLs: ...`).
  - Счётчик установленных хуков (`15/15`) всегда отображается в оверлее и в логе; при неполном совпадении AOB выводится красное предупреждение `⚠ Хуки: X/15 (нужно обновление!)`.
  - Режим отлова непереведённых сырых строк (`debug_dump=1` в `ed_loc_config.ini`): уникальные непатченные ASCII-строки из `Hook_TextMeshEncode` и `TextField::textSet`/`htmlTextSet` дампируются в `ed_raw_dump.log`.
- **Оверлей (`F6`) и жизненный цикл DLL:**
  - Автодетект и выбор языка оверлея (`overlay_lang=0|1|2`, `Auto / RU / EN`), человекочитаемые имена хоткеев (`MapVirtualKeyW` + `GetKeyNameTextW`), возврат позиции в рабочую область монитора (`ClampOverlayToMonitor()`), безопасный `DLL_PROCESS_DETACH` (`lpvReserved != nullptr` guard).
- **Валидация патчей (`cyrillic-hook/validate_patches.py`) и CI (`.github/workflows/`):**
  - `validate_patches.py` проверяет `ed_loc_patch.json` и `ed_raw_patch.json` на UTF-8 без BOM, дубликаты ключей, невидимые символы и лимиты буферов.
  - `build-hook.yml` собирает `DINPUT8.dll` и прогоняет `run_tests.bat` на `windows-latest` при изменениях в `cyrillic-hook/**`; `release.yml` публикует готовый архив по тегам `v*`.
- **Фикс инженера Bill Turner (`Hook_LookupEngineerField` `0x140E799A0`, AOB):** исправляет серверную подстановку локализованного названия родной системы (`Алиот`, `Сириус`, `Ахенар`, `Солнце`/`Сол`, `Колония`, `Вега`, `Процион`, `Альтаир`) и логирует любые другие не-ASCII `Homeworld`.
- **Подсказки клавиш только EN (`Hook_GetKeyNamesForLayout` `0x1405CAE20`, AOB):** при `en_key_hints=1` подменяет `layoutId = 0x0409` (EN-US QWERTY) для таблицы отображаемых имён клавиш (не затрагивая ввод текста в чате).
- **Статический HTML внутри SWF (`Hook_ParseHtmlW` `0x14033E130` / `0x14033F750`, AOB):** перехватывает общую `wchar_t*` точку `StyledText::ParseHtml` (обе ветки UTF-8 и UTF-16, включая `DefineEditText` через `GFx::Translator`) и переводит односегментные HTML-строки (например, `RIGS` в `humanoid_hud`, `Success ChANCE:` в `cockpitexternalpanel`) через `ed_raw_patch.json` (`ExtractSingleHtmlTextSpanW`).
- **3D `TextMesh` нативная `Ъ`:** расширены таблицы (`74 → 78`, `0xCC → ячейка 86`), кернинг (`248 → 251`, `Ъ: -0.17f`) и синтез глифа `Ъ` из `Ь` + верхняя перекладина в `Hook_CreateTexture2D` с 2×2 box-фильтрацией mip-уровней `1..5`.
- **`ed_loc_patch.json` (110 ключей):** Issue #84640, недостающие субтитры костюма Odyssey (`v01_suitfeedback_*`), `commonui_high/medium/low/depleted/buyarx/purchase/search`, унификация `Флотоносец`, восстановление `Lynx Highliner`, фикс дубля `location_system_name` (`"$#name;"`), единицы дистанции в `$TitleFont` (`св.с`, `ксв.с`, `а.е.`, `св.л.`, `ксв.л.`), `Чат голосового канала`, `Сверн.`, сокращение длинных модулей `Mk II`, фиксы панели 3 ТРП (`Вызвать`/`Отменить вызов`, `Отм. стык.`, `Буровая`), банка эскадрильи, предупреждений операций и вкладки магазина / уровни преступности из обновления L&D (`4.5.0.0`).
- **Crash-логгер (`CrashVehHandler`):** `AddVectoredExceptionHandler` в `DINPUT8.dll` логирует фатальные исключения (`0xC0000005` и др.) с `module+RVA`, регистрами и 16 фреймами `CaptureStackBackTrace` в `ed_cyrillic_font.log`.

---

## 18. Модульная система плагинов (C-ABI v2 / `ed_plugin_sdk.h`)

В `DINPUT8.dll` встроен динамический загрузчик плагинов, единый SDK `ed_plugin_sdk.h`, стартовый шаблон `plugin-template/` и тестируемые заголовки ядра и загрузчика:

| Компонент | Файлы | Назначение |
| :--- | :--- | :--- |
| Ядро + загрузчик | `DINPUT8.dll` (`dinput8.cpp`, `ed_loc_core.h`, `ed_plugin_loader.h`, `ed_plugin_api.h`) | Шрифты, локализация (`:txt`/raw/3D), FOV, оверлей `F6`, автообнаружение и жизненный цикл плагинов |
| Единый SDK плагинов | `ed_plugin_sdk.h`, `ed_hook_util.h`, `ed_plugin_api.h`, `plugin-template/`, `docs/PLUGINS.md` | Один заголовок `#include "ed_plugin_sdk.h"`, `edsdk::Context` / `Runtime()`, `DetourN`, `VTableHook`, макрос `ED_DEFINE_PLUGIN` |

### Менеджер плагинов и единый SDK (`ed_plugin_api.h` + `ed_plugin_loader.h` + `ed_plugin_sdk.h`)
- **Контракт C-ABI v2 (`ED_PLUGIN_API_VERSION = 2`):**
  - Обязательные экспорты: `EdPlugin_QueryInfo(EdPluginInfo*)`, `EdPlugin_Init(const EdPluginHostApi*, bool)`, `EdPlugin_Shutdown()`, `EdPlugin_SetEnabled(bool)`.
  - Опциональные экспорты диагностики: `EdPlugin_GetHooksInstalled()`, `EdPlugin_GetHooksTotal()`.
  - `EdPluginHostApi` передаёт плагинам колбэки `LogLine`, `IsOverlayRussian` и `IsOverlayOpen`.
- **Единый шаблон `ed_plugin_sdk.h` (`namespace edsdk`):**
  - Подключение одного заголовка `#include "ed_plugin_sdk.h"` реэкспортирует `ed_hook_util.h` (`FindPattern` с перегрузкой для массива, `ResolveRel32Call`, `ResolveRipRel`, `DetourN`, `PatchVTableSlot`, `VTableHook`, Win32/GDI-хелперы).
  - `edsdk::PluginDescriptor` задаёт метаданные (`id`, `nameRu`, `nameEn`, `version`, `defaultEnabled`, `hooksTotal`).
  - `edsdk::Context` / `edsdk::Runtime()` (constant-initialized, безопасен в `DllMain`) предоставляет лог с автопрефиксом `[<id>] `, атомарный `IsEnabled()`, `IsOverlayOpen()`, `IsOverlayRussian()`, `GameTextSection()`, счётчик хуков (`AddInstalledHook()` / `SetHooksInstalled()`), и INI-хелперы (`ReadIniInt`, `WriteIniInt`, `ReadIniString`, `WriteIniString` с автопутём `ed_<id>.ini`).
  - Макрос `ED_DEFINE_PLUGIN(desc, onInit, onShutdown, onEnabledChanged)` генерирует `DllMain` и все 6 экспортов C-ABI v2 (`EdPlugin_GetHooksTotal()` возвращает `desc.hooksTotal` напрямую, корректно работая и до `EdPlugin_Init`).
- **Автопоиск (`CollectCandidateDlls`):** сканируется строго `plugins\` рядом с `DINPUT8.dll` — сначала подпапки первого уровня `plugins\<папка>\*.dll` (рекомендуемый формат, чтобы DLL и её `.ini` удалялись одной папкой), затем прямые `plugins\*.dll`. Папки с суффиксом `.disabled` (без учёта регистра), файлы вне `plugins\` и глубже одного уровня вложенности полностью игнорируются (`LoadLibraryW` не вызывается). При совпадении `info.id` загружается первый по алфавиту, дубликат выгружается.
- **UI и конфиг:** загруженные плагины автоматически появляются в разделе «Дополнения» оверлея `F6` со счётчиком хуков (`X/Y`), состояние сохраняется в `ed_loc_config.ini` как `plugin_<id>=0|1`.

### Автоматические тесты (`cyrillic-hook/run_tests.bat`)
Скрипт `run_tests.bat` компилирует с `/W4` и запускает наборы C++20 unit-тестов ядра + валидатор JSON:
- `test_loc_core.cpp`: `LocArena` (8-байтное выравнивание, рост чанков, перезапись ключей), JSON/UTF-8 парсер (BOM, escape-последовательности, суррогатные пары), парсер бинарного формата `EDLP` v1 (включая реальные `ed_loc_en.bin` / `ed_loc_ru.bin` / `ed_loc_patch.json` / `ed_raw_patch.json`), матрица режимов RU/EN и парсинг `plugin_<id>=0|1`.
- `test_plugin_loader.cpp`: `edplug::PluginManager` с mock-бэкендом (ABI v2, отсутствие экспортов, пустой `id`, дедупликация дублей, отказ `Init`, приоритет INI над `defaultEnabled`, `Toggle`, `ShutdownAll`), поиск кандидатов на диске (`plugins\<папка>\*.dll` + `plugins\*.dll`, игнорирование DLL вне `plugins\` и глубже 1 уровня), проверка экспортов `plugin-template/ed_plugin_example.dll` (если собран), а также юнит-тесты `edsdk::Context`, диспетчеров и `edsdk::VTableHook`.
- `validate_patches.py`: валидация `ed_loc_patch.json` и `ed_raw_patch.json`.
