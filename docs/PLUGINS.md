# Разработка плагинов для ED RU FIX (SDK и C-ABI v2)

`DINPUT8.dll` включает встроенный загрузчик плагинов. Любой разработчик может собрать собственную 64-битную DLL и подключить её к игре без пересборки `DINPUT8.dll`.

Все плагины пишутся по единому шаблону с одним заголовком — `cyrillic-hook/ed_plugin_sdk.h`.

---

## Поиск и загрузка плагинов

При старте `EliteDangerous64.exe` прокси-библиотека `DINPUT8.dll` сканирует только подпапку `plugins\` рядом с собой (на 1 уровень вложенности):

| Приоритет | Расположение (относительно `DINPUT8.dll`) | Маска файлов | Назначение |
| :--- | :--- | :--- | :--- |
| 1 (рекомендуется) | `plugins\<папка_плагина>\` | `*.dll` | Изолированная папка плагина (DLL + его `.ini` и ресурсы рядом; для удаления достаточно удалить папку) |
| 2 | `plugins\` | `*.dll` | Одиночный файл плагина прямо в `plugins\` |

DLL вне папки `plugins\`, папки с суффиксом `.disabled` (например, `plugins\my_mod.disabled\`, без учёта регистра) и файлы глубже одного уровня вложенности (`plugins\<a>\<b>\*.dll`) загрузчик полностью пропускает и вообще не загружает в процесс.

Правила загрузчика (`cyrillic-hook/ed_plugin_loader.h`):
- Все кандидаты проверяются на наличие 4 обязательных экспортов C-ABI v2 и совпадение `apiVersion == 2`. Вызовы `QueryInfo`, `Init`, `Shutdown`, `SetEnabled` и опций защищены SEH-обёрткой (`__try/__except`) — исключение в плагине не роняет игру.
- Ошибки загрузки (ошибка `LoadLibrary`, неверный ABI, дубль `id`, возврат `false` из `Init`, SEH-исключение) пишутся в `ed_cyrillic_font.log` и отображаются в предупреждении внизу меню `F6`.
- Подпапки и файлы перебираются в алфавитном порядке (сначала `plugins\<папка>\*.dll`, затем `plugins\*.dll`). Уникальность определяется по `id`: если два файла возвращают одинаковый `id`, загружается первый по порядку, а дубль выгружается.
- Загруженные плагины сортируются по `id` и автоматически появляются в меню `F6`.
- Состояние тумблера сохраняется в `ed_loc_config.ini` (`plugin_<id>=0/1`), а назначенные в `F6` горячие клавиши — как `hotkey_plugin_<id>=<vk>`.
- В меню `F6` для любого плагина доступны: боковая панель настроек (`→` или клик по `▸`), привязка хоткея (`H`, с всплывающим уведомлением в игре), горячая перезагрузка DLL (`R` или правый клик) и открытие папки плагина (`O`).

---

## Быстрый старт

Готовый стартовый проект лежит в папке [`plugin-template/`](../plugin-template/).

### 1. Минимальный плагин

Подключите один заголовок `ed_plugin_sdk.h`, опишите метаданные в `PluginDescriptor`, реализуйте нужные функции жизненного цикла и завершите файл макросом `ED_DEFINE_PLUGIN`:

```cpp
#include "ed_plugin_sdk.h"

static constexpr edsdk::PluginDescriptor kPlugin = {
    .id             = "my_plugin",
    .nameRu         = L"Мой плагин",
    .nameEn         = L"My Plugin",
    .version        = "1.0.0",
    .defaultEnabled = true,
    .hooksTotal     = 0,
};

static bool OnInit(edsdk::Context& ctx) {
    const int val = ctx.ReadIniInt(L"settings", L"value", 10);
    ctx.Log("Started (enabled=%d, value=%d)", ctx.IsEnabled() ? 1 : 0, val);
    return true;
}

static void OnShutdown(edsdk::Context& ctx) {
    ctx.Log("Stopped.");
}

static void OnEnabledChanged(edsdk::Context& ctx, bool enabled) {
    ctx.Log("Enabled: %d", enabled ? 1 : 0);
}

ED_DEFINE_PLUGIN(kPlugin, OnInit, OnShutdown, OnEnabledChanged)
```

Если `OnShutdown` или `OnEnabledChanged` не нужны, вместо них можно передать `nullptr`.

Макрос `ED_DEFINE_PLUGIN` сам генерирует:
- `DllMain` (сохраняет `HMODULE` плагина и вызывает `DisableThreadLibraryCalls`);
- все 6 экспортов C-ABI v2 (`EdPlugin_QueryInfo`, `EdPlugin_Init`, `EdPlugin_Shutdown`, `EdPlugin_SetEnabled`, `EdPlugin_GetHooksInstalled`, `EdPlugin_GetHooksTotal`).

### 2. Сборка

Требуется Visual Studio с компилятором MSVC x64 (C++20).

Через готовый скрипт в `plugin-template\`:

```cmd
cd plugin-template
build_plugin.bat
```

Или для своего файла:

```cmd
build_plugin.bat ed_plugin_my_mod.cpp
```

Эквивалентная ручная команда из x64 Native Tools Command Prompt:

```cmd
cl /nologo /std:c++20 /utf-8 /O2 /MT /LD /EHsc /W4 /I..\cyrillic-hook ed_plugin_my_mod.cpp user32.lib gdi32.lib /link /OUT:ed_plugin_my_mod.dll
```

Ключ `/MT` линкованием встраивает CRT в DLL, чтобы плагин не зависел от версии `vcruntime` на машине игрока.

### 3. Установка в игру

Скопируйте собранную DLL в отдельную папку внутри `plugins\` рядом с `EliteDangerous64.exe`:

```text
<Steam>\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64\plugins\my_mod\ed_plugin_my_mod.dll
```

Настройки плагина (`ed_<id>.ini` через `ctx.ReadIniInt` / `ctx.WriteIniInt` и `ctx.GetSiblingPath`) автоматически создаются рядом с DLL внутри этой же папки — для полного удаления плагина пользователю достаточно удалить папку `plugins\my_mod\`.

Запустите игру, откройте оверлей `F6` и проверьте запись в `ed_cyrillic_font.log`.

---

## Справочник SDK (`ed_plugin_sdk.h`)

Заголовок `cyrillic-hook/ed_plugin_sdk.h` включает `ed_plugin_api.h` и `ed_hook_util.h` и выводит все типы и функции в единое пространство имён `edsdk::`.

### Паспорт плагина (`edsdk::PluginDescriptor`)

| Поле | Тип | Назначение |
| :--- | :--- | :--- |
| `id` | `const char*` | Стабильный ASCII-ключ (латиница, цифры, `_`, `-`). Используется для `plugin_<id>` в `ed_loc_config.ini`, префикса лога `[<id>]` и дедупликации. |
| `nameRu` | `const wchar_t*` | Название пункта в русском оверлее `F6`. |
| `nameEn` | `const wchar_t*` | Название пункта в английском оверлее `F6`. |
| `version` | `const char*` | Строка версии (например, `"1.0.0"`). |
| `defaultEnabled` | `bool` | Состояние по умолчанию, если ключа ещё нет в `ed_loc_config.ini`. |
| `hooksTotal` | `int` | Ожидаемое число хуков. Если `> 0`, оверлей показывает счётчик `X/Y` и предупреждает, если часть хуков не установилась. |
| `descRu` / `descEn` | `const wchar_t*` | Опциональное RU/EN описание плагина для внешних лаунчеров (экспортируется автоматически через `EdPlugin_GetDescription`). |

### Контекст выполнения (`edsdk::Context` и `edsdk::Runtime()`)

В колбэки `OnInit`, `OnShutdown`, `OnEnabledChanged` контекст передаётся параметром `ctx`. Из любых других функций (хуков движка, оконной процедуры `WndProc`, фоновых потоков) доступен синглтон `edsdk::Runtime()`.

| Метод | Описание |
| :--- | :--- |
| `Log(fmt, ...)` | Пишет в изолированный лог плагина `<папка_DLL>\ed_<id>.log` (с ротацией в `.prev.log` при старте и таймстампом `[HH:MM:SS]`). |
| `LogRaw(fmt, ...)` | Пишет в `<папка_DLL>\ed_<id>.log` без префикса `[<id>]`. |
| `LogHost(fmt, ...)` | Пишет критичную строку напрямую в общий `ed_cyrillic_font.log`. |
| `ShowToast(fmt, ...)` | Показывает неактивирующее всплывающее уведомление (1.5 с) в углу экрана через `DINPUT8.dll` (потокобезопасно, no-op в offline-режиме). |
| `GameVersion()` | Возвращает версию `EliteDangerous64.exe` (например `"4.4.2.1"`). |
| `FindPattern(pat)` | Кэшированный AOB-поиск в `.text` игры через хост (с fallback на локальный скан). |
| `IsEnabled()` | Атомарно возвращает текущее состояние тумблера плагина в `F6`. |
| `IsInitialized()` / `IsDimmedByMaster()` | Позволяют отличать игровой запуск от offline-инспекции опций внешними лаунчерами. |
| `IsOverlayOpen()` | Возвращает `true`, пока открыто меню `F6`. Удобно для показа панелей настроек и режима перетаскивания HUD. |
| `IsOverlayRussian()` | Возвращает `true`, если в оверлее `F6` выбран русский язык. |
| `SelfModule()` | `HMODULE` самой DLL плагина. |
| `GameModule()` | `HMODULE` процесса `EliteDangerous64.exe`. |
| `GameTextSection()` | Возвращает `edsdk::TextSection { start, size }` для секции `.text` игры. |
| `AddInstalledHook()` | Атомарно увеличивает счётчик установленных хуков на 1. |
| `SetHooksInstalled(n)` | Задаёт точное число установленных хуков. |
| `HooksInstalled()` / `HooksTotal()` | Текущее и ожидаемое количество хуков. |
| `GetSiblingPath(name, buf)` | Строит полный путь к файлу `name` в той же папке, где лежит DLL плагина. |
| `GetIniPath(buf, name)` | Путь к INI-файлу плагина. При `name == nullptr` используется `ed_<id>.ini` рядом с DLL. |
| `ReadIniInt(sec, key, def, file)` | Читает `int` из INI (`file` опционален). |
| `WriteIniInt(sec, key, val, file)` | Записывает `int` в INI (`file` опционален). |
| `ReadIniString(...)` / `WriteIniString(...)` | Чтение и запись строковых значений в INI. |

### Поиск сигнатур и хуки

Все функции в `edsdk::` работают без жёстких RVA — адреса ищутся по AOB-паттернам в `.text`:

```cpp
// -1 означает wildcard-байт (любое значение)
static const int16_t kPat[] = {
    0x48, 0x89, 0x5c, 0x24, 0x18,
    0x48, 0x8d, 0x05, -1, -1, -1, -1,
};

const edsdk::TextSection ts = ctx.GameTextSection();
uint8_t* addr = edsdk::FindPattern(ts, kPat);
```

| Инструмент | Назначение |
| :--- | :--- |
| `edsdk::FindPattern(ts, pat)` | Поиск AOB-массива `int16_t[]` (`-1` = любой байт) в `.text`. Первые 3 байта паттерна должны быть фиксированными (`>= 0`). |
| `edsdk::FindPatternAll(ts, pat, cb)` | Перебор всех вхождений AOB-паттерна в `.text` (возврат `false` из `cb` останавливает скан). |
| `edsdk::MatchBytes(addr, expected)` | Проверка префикса байтов функции перед патчем VTable. |
| `edsdk::ResolveRel32Call(instr)` | Вычисляет целевой адрес инструкции `E8 rel32` (`CALL`) или `E9 rel32` (`JMP`). |
| `edsdk::ResolveRipRel(dispAddr, nextInstr)` | Вычисляет RIP-relative адрес (например, для `lea rax, [rip+disp32]`). |
| `edsdk::DetourN` | Патч пролога функции (`Install(addr, hookFn, patchLen)` где `patchLen` от `14` до `24` на границе инструкций, `Orig<Fn>()` для вызова оригинала, `Restore()` при выгрузке). |
| `edsdk::VTableHook` | Атомарная подмена слота виртуальной таблицы (`Install(vt, slotIndex, hookFn)`, `Orig<Fn>()`, `Restore()`). |
| `edsdk::PatchVTableSlot(vt, idx, newFn, outOrig)` | Низкоуровневая замена одного слота VTable через `VirtualProtect` + `InterlockedExchangePointer`. |

Пример пары `DetourN` и `VTableHook`:

```cpp
using UpdateFn = void(__fastcall*)(void* self, float dt);
static edsdk::DetourN g_UpdateDetour;

static void __fastcall Hook_Update(void* self, float dt) {
    if (edsdk::Runtime().IsEnabled()) {
        // Логика плагина
    }
    g_UpdateDetour.Orig<UpdateFn>()(self, dt);
}
```

### Утилиты для HUD и окон настроек

| Утилита | Назначение |
| :--- | :--- |
| `edsdk::HudWindow` | Готовая обвязка для layered HUD-окна (`Create`, `SyncState` с авто-`WS_EX_TRANSPARENT`, `DoubleBufferedPaint`, `ClampRectToMonitor`). |
| `edsdk::OptionSet<N>` | Декларативная таблица опций `F6` (`Bool` / `IntStep` / `Enum` / `Action`) с автоматическим чтением/записью INI и offline-режимом. |
| `edsdk::IsOurProcessForeground()` | Возвращает `true`, если активное окно принадлежит процессу игры (прячет HUD при `Alt+Tab`). |
| `edsdk::FillBox(hdc, l, t, r, b, color)` | Быстрая заливка прямоугольника в GDI. |
| `edsdk::ClampAlpha(a)` / `AlphaToPct(a)` / `StepAlpha(a, deltaPct)` | Управление прозрачностью окна (20%–100% с шагом). |

Рекомендации по окнам в Win32:
- Создавайте HUD/панель в отдельном UI-потоке со стилями `WS_POPUP` и `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE`, а в `WM_MOUSEACTIVATE` возвращайте `MA_NOACTIVATE`, чтобы клики по панели не перехватывали фокус у игры.
- В режиме геймплея добавляйте `WS_EX_TRANSPARENT` (click-through) и снимайте его только при `ctx.IsOverlayOpen()`.
- Поскольку проект компилируется без макроса `UNICODE`, передавайте системные курсоры в `LoadCursorW` через `MAKEINTRESOURCEW(32512)` (`IDC_ARROW`) или `MAKEINTRESOURCEW(32646)` (`IDC_SIZEALL`).

---

## Правила жизненного цикла и устойчивости

1. **Не выполняйте тяжёлую работу в `DllMain`.** `ED_DEFINE_PLUGIN` сам генерирует безопасный `DllMain`; всю инициализацию, поиск сигнатур, чтение INI и запуск потоков делайте в `OnInit`.
2. **Откат при ошибке инициализации.** Если критичные сигнатуры не найдены (например, после выхода патча игры), верните `false` из `OnInit` — предварительно восстановив уже поставленные хуки. Загрузчик освободит DLL, не ломая игру.
3. **Чистое завершение в `OnShutdown`.** Сначала остановите и дождитесь завершения своих потоков (`PostMessageW(..., WM_CLOSE, ...)` + `WaitForSingleObject`), затем вызовите `.Restore()` для каждого `DetourN` и `VTableHook`.
4. **Мгновенная реакция на `F6`.** Внутри хуков проверяйте `edsdk::Runtime().IsEnabled()` (это один атомарный read без блокировок), чтобы выключение плагина в оверлее отключало эффект сразу без перезапуска игры.
5. **Проверяйте байты перед патчем VTable.** После разрешения VTable через RIP-relative инструкцию сверьте первые 8–12 байт целевой функции через `memcmp`, чтобы после обновления `EliteDangerous64.exe` не перезаписать чужой слот.

---

## Чистый C-ABI v2 (для C, Rust, Zig и других языков)

Если плагин пишется не на C++ и не использует `ed_plugin_sdk.h`, достаточно экспортировать функции со стандартным C-вызовом (`extern "C"`, без декорирования имён) из 64-битной Windows DLL.

```c
#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

#define ED_PLUGIN_API_VERSION 2

typedef struct EdPluginHostApi {
    uint32_t apiVersion;
    void (*LogLine)(const char* msg);
    bool (*IsOverlayRussian)(void);
    bool (*IsOverlayOpen)(void);
} EdPluginHostApi;

typedef struct EdPluginInfo {
    uint32_t       apiVersion;     // должно быть равно 2
    const char*    id;             // стабильный ASCII-ключ (обязателен, непустой)
    const wchar_t* nameRu;         // UTF-16LE строка для RU-меню
    const wchar_t* nameEn;         // UTF-16LE строка для EN-меню
    const char*    version;        // ASCII строка версии
    bool           defaultEnabled; // состояние по умолчанию
} EdPluginInfo;

// Обязательные экспорты:
__declspec(dllexport) bool EdPlugin_QueryInfo(EdPluginInfo* outInfo);
__declspec(dllexport) bool EdPlugin_Init(const EdPluginHostApi* host, bool enabledInitially);
__declspec(dllexport) void EdPlugin_Shutdown(void);
__declspec(dllexport) void EdPlugin_SetEnabled(bool enabled);

// Опциональные экспорты (для счётчика хуков и опций в F6 / внешних лаунчерах):
__declspec(dllexport) int         EdPlugin_GetHooksInstalled(void);
__declspec(dllexport) int         EdPlugin_GetHooksTotal(void);
__declspec(dllexport) int         EdPlugin_GetOptionCount(void);
__declspec(dllexport) bool        EdPlugin_GetOption(int idx, EdPluginOption* outOpt);
__declspec(dllexport) void        EdPlugin_StepOption(int idx, int dir);
__declspec(dllexport) bool        EdPlugin_SetOptionText(int idx, const wchar_t* value);
__declspec(dllexport) void        EdPlugin_OnOverlayToggled(bool open);
__declspec(dllexport) const char* EdPlugin_GetTargetGameVersion(void);
```

Важные детали ABI:
- Указатели `id`, `nameRu`, `nameEn`, `version` в `EdPluginInfo` должны оставаться валидными как минимум до возврата из `EdPlugin_QueryInfo` (проще всего возвращать строковые литералы).
- Скопируйте структуру `*host` по значению внутри `EdPlugin_Init` (не сохраняйте сам указатель `host`).
- `EdPlugin_GetHooksTotal()`, `EdPlugin_GetOptionCount()`, `EdPlugin_GetOption()` и `EdPlugin_StepOption()` могут вызываться внешними инструментами и тестами **до `EdPlugin_Init()`** (offline-режим) — загружайте `.ini` лениво и проверяйте `ctx.IsDimmedByMaster()` вместо `!ctx.IsEnabled()`.

---

## Стартовый шаблон и диагностика

Готовый минимальный исходник плагина на `ed_plugin_sdk.h`:
- [`plugin-template/ed_plugin_example.cpp`](../plugin-template/ed_plugin_example.cpp) — стартовый шаблон с `PluginDescriptor`, INI-настройками и комментариями по установке AOB-хуков.
- [`plugin-template/build_plugin.bat`](../plugin-template/build_plugin.bat) — скрипт сборки DLL под MSVC x64.

### Если плагин не появился в меню F6

1. Проверьте `ed_cyrillic_font.log` в папке игры: строки `[plugins]` показывают, какие DLL были найдены и загружены.
2. Убедитесь, что DLL собрана под **x64** (32-битная DLL не загрузится в `EliteDangerous64.exe`).
3. Проверьте расположение файла: DLL должна лежать в `plugins\<папка>\<имя>.dll` (или `plugins\<имя>.dll`) рядом с `DINPUT8.dll` — файлы в корне папки игры и глубже одного уровня вложенности не сканируются.
4. Убедитесь, что в `plugins\` нет второй копии плагина с тем же `id`.
