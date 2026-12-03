// ============================================================================
// ED RU FIX — Шаблон пользовательского плагина (C-ABI v2 / ed_plugin_sdk.h)
//
// Сборка (из папки plugin-template):
//   build_plugin.bat
//
// Установка:
//   Скопируйте собранный .dll в отдельную папку внутри plugins\ каталога игры:
//     <Elite Dangerous>\Products\elite-dangerous-odyssey-64\plugins\example\
//   Конфиг ed_example.ini создаётся рядом с DLL — для удаления плагина достаточно удалить папку.
//
// Полная документация: docs/PLUGINS.md
// ============================================================================

#include "ed_plugin_sdk.h"

// 1. Паспорт плагина: отображается в оверлее F6 и сохраняется в ed_loc_config.ini
//    под ключом plugin_<id>=0|1.
static constexpr edsdk::PluginDescriptor kPlugin = {
    .id             = "example",            // уникальный ASCII-идентификатор
    .nameRu         = L"Пример плагина",    // название в русском меню F6
    .nameEn         = L"Example Plugin",    // название в английском меню F6
    .version        = "1.0.0",
    .defaultEnabled = true,                 // состояние по умолчанию при первом запуске
    .hooksTotal     = 0,                    // сколько хуков ожидается (0 — если без хуков)
    .descRu         = L"Стартовый шаблон плагина ED RU FIX с примером INI и опций F6.",
    .descEn         = L"Starter ED RU FIX plugin template with INI and F6 options example.",
};

// Пример состояния плагина (атомарно доступно из хуков и UI-потока).
static int  g_SampleValue = 42;
static bool g_SampleFlag  = true;
static bool g_CfgLoaded   = false;

static void EnsureConfigLoaded(edsdk::Context& ctx) {
    if (g_CfgLoaded) return;
    g_CfgLoaded   = true;
    g_SampleValue = ctx.ReadIniInt(L"settings", L"sample_value", 42);
    g_SampleFlag  = ctx.ReadIniInt(L"settings", L"sample_flag", 1) != 0;
}

// Пример объявления хуков (раскомментируйте, если плагин патчит движок):
// static edsdk::DetourN    g_MyDetour;
// static edsdk::VTableHook g_MyVTableHook;

// 2. Инициализация: вызывается один раз при загрузке DLL в DINPUT8.dll.
//    Возврат false отменяет загрузку и выгружает DLL.
static bool OnInit(edsdk::Context& ctx) {
    // Чтение/запись настроек из <папка_DLL>\ed_example.ini
    EnsureConfigLoaded(ctx);
    ctx.WriteIniInt(L"settings", L"sample_value", g_SampleValue);

    // Доступ к секции .text процесса EliteDangerous64.exe для AOB-поиска:
    const edsdk::TextSection ts = ctx.GameTextSection();
    if (!ts.start) {
        ctx.Log("Failed to locate .text section.");
        return false;
    }

    // Пример установки AOB-хука (для этого установите .hooksTotal = 1):
    // static const int16_t kMyPat[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, -1, -1 };
    // if (uint8_t* addr = ctx.FindPattern(kMyPat)) {
    //     if (g_MyDetour.Install(addr, reinterpret_cast<void*>(&MyHookFn), 15)) {
    //         ctx.AddInstalledHook();
    //     }
    // }

    // Лог пишется в <папка_DLL>\ed_example.log (с ротацией в ed_example.prev.log).
    ctx.Log("Initialized v%s (game=%s, enabled=%d, sample=%d, .text=%zu bytes)",
            kPlugin.version, ctx.GameVersion(), ctx.IsEnabled() ? 1 : 0, g_SampleValue, ts.size);
    return true;
}

// 3. Корректное завершение: вызывается при выгрузке игры / DINPUT8.dll или Reload.
//    Остановите фоновые потоки и восстановите все DetourN / VTableHook.
static void OnShutdown(edsdk::Context& ctx) {
    // g_MyVTableHook.Restore();
    // g_MyDetour.Restore();
    ctx.Log("Shutdown complete.");
}

// 4. Реакция на переключение тумблера в меню F6 (можно передать nullptr, если не нужна).
static void OnEnabledChanged(edsdk::Context& ctx, bool enabled) {
    ctx.Log("Toggled: %s", enabled ? "ON" : "OFF");
}

// 5. Опционально: подпункты настроек в боковой панели F6 (без отдельного Win32-окна).
static int OnGetOptionCount(edsdk::Context&) { return 2; }

static bool OnGetOption(edsdk::Context& ctx, int idx, EdPluginOption* out) {
    if (!out) return false;
    EnsureConfigLoaded(ctx);
    const bool dimmed = ctx.IsDimmedByMaster();
    if (idx == 0) {
        *out = { ED_OPT_BOOL, L"Пример флага", L"Sample flag", g_SampleFlag, nullptr, nullptr, dimmed };
        return true;
    }
    if (idx == 1) {
        static wchar_t s_ValBuf[32];
        swprintf_s(s_ValBuf, L"%d", g_SampleValue);
        *out = { ED_OPT_CHOICE, L"Значение", L"Value", false, s_ValBuf, s_ValBuf, dimmed };
        return true;
    }
    return false;
}

static void OnStepOption(edsdk::Context& ctx, int idx, int dir) {
    EnsureConfigLoaded(ctx);
    if (idx == 0) {
        g_SampleFlag = !g_SampleFlag;
        ctx.WriteIniInt(L"settings", L"sample_flag", g_SampleFlag ? 1 : 0);
    } else if (idx == 1) {
        g_SampleValue += (dir < 0) ? -1 : 1;
        ctx.WriteIniInt(L"settings", L"sample_value", g_SampleValue);
    }
}

// 6. Единая точка регистрации: генерирует DllMain и экспорты C-ABI v2.
ED_DEFINE_PLUGIN(kPlugin, OnInit, OnShutdown, OnEnabledChanged)
ED_DEFINE_PLUGIN_OPTIONS(OnGetOptionCount, OnGetOption, OnStepOption)
