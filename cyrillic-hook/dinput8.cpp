#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "version.h"
#include "ed_plugin_api.h"
#include "ed_loc_core.h"
#include "ed_plugin_loader.h"

// ============================================================================
// ScaleformLanguageData layout (EliteDangerous64.exe 4.4.2.1)
// ============================================================================
#pragma pack(push, 8)
struct FontMapEntry {
    const char* alias;   // +0x00
    const char* target;  // +0x08
    uint16_t    flags;   // +0x10
    uint8_t     pad[6];
};

struct ScaleformLanguageData {
    const char**  font_libs;     // +0x00
    uint32_t      num_font_libs; // +0x08
    uint32_t      pad0;
    FontMapEntry* font_maps;     // +0x10
    uint32_t      num_font_maps; // +0x18
    uint32_t      pad1;
};

struct CobraString {
    uint64_t len;        // +0x00
    uint64_t cap;        // +0x08
    uint32_t refcount;   // +0x10
    char     chars[1];   // +0x14 (null-terminated)
};

struct ResourceEntry {
    uint64_t reserved;   // +0x00
    uint64_t data_ptr;   // +0x08 (low 2 bits = status flags; 0 = loaded)
};

// Scaleform GFx4 AS3 string & value layout (x64)
struct ASStringNode {
    const char*   pData;     // +0x00 (null-terminated UTF-8)
    void*         pManager;  // +0x08
    ASStringNode* pLower;    // +0x10
    uint32_t      RefCount;  // +0x18
    uint32_t      HashFlags; // +0x1C
    uint32_t      Size;      // +0x20 (UTF-8 byte length)
    uint32_t      pad;
};

struct AS3Value {
    uint32_t      Flags;     // +0x00 (Flags & 0x1F == 0x0C -> kString)
    uint32_t      pad0;
    void*         Bonus;     // +0x08
    ASStringNode* VStr;      // +0x10
};
#pragma pack(pop)

static_assert(sizeof(FontMapEntry) == 0x18, "FontMapEntry must be 0x18 bytes");
static_assert(sizeof(ScaleformLanguageData) == 0x20, "ScaleformLanguageData must be 0x20 bytes");

// Exact Russian ScaleformLanguageData from \global\localised\russian\ru.ovl
static const char* g_CyrillicFontLibs[] = {
    "fonts_cyrillic"
};

static FontMapEntry g_CyrillicFontMaps[] = {
    { "$ParagraphFont",     "Hypatia Sans Pro", 0, {} },
    { "$BoldParagraphFont", "Hypatia Sans Pro", 0, {} },
    { "$TitleFont",         "Hypatia Sans Pro", 0, {} },
    { "$NumeralFont",       "Hypatia Sans Pro", 0, {} },
    { "Euro Caps",          "Hypatia Sans Pro", 0, {} },
    { "Sintony",            "Hypatia Sans Pro", 0, {} },
    { "Sintony Bold",       "Hypatia Sans Pro", 0, {} },
    { "Telegrama Render",   "Hypatia Sans Pro", 0, {} },
};

static ScaleformLanguageData g_CyrillicLangData = {
    g_CyrillicFontLibs,
    1,
    0,
    g_CyrillicFontMaps,
    8,
    0
};

static FontMapEntry g_CustomFontMaps[6] = {
    { "$ParagraphFont",     "Sintony",          0, {} },
    { "$BoldParagraphFont", "Sintony Bold",     0, {} },
    { "$TitleFont",         "Euro Caps",        0, {} },
    { "$NumeralFont",       "Telegrama Render", 0, {} },
    { "Arial",              "Sintony",          0, {} },
    { "Times New Roman",    "Sintony",          0, {} },
};

static ScaleformLanguageData g_CustomFontLangData = {
    g_CyrillicFontLibs, // still loads "fonts_cyrillic:gfx", whose CFX buffer we swap to ed_custom_fonts.gfx
    1,
    0,
    g_CustomFontMaps,
    6,
    0
};

// ============================================================================
// Helpers: path & logging next to our DLL
// ============================================================================
static HMODULE g_SelfModule = nullptr;

static bool GetSiblingPath(const wchar_t* filename, wchar_t outPath[MAX_PATH]) {
    if (!GetModuleFileNameW(g_SelfModule, outPath, MAX_PATH)) return false;
    wchar_t* slash = wcsrchr(outPath, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - outPath), filename);
    return true;
}

static SRWLOCK g_LogLock         = SRWLOCK_INIT;
static size_t  g_LogBytesWritten = 0;
static bool    g_LogCapNoted     = false;
static constexpr size_t kLogMaxBytes = 512 * 1024;

static void RotateLogFile() {
    wchar_t curPath[MAX_PATH]  = {};
    wchar_t prevPath[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_cyrillic_font.log", curPath) ||
        !GetSiblingPath(L"ed_cyrillic_font.prev.log", prevPath)) {
        return;
    }
    AcquireSRWLockExclusive(&g_LogLock);
    MoveFileExW(curPath, prevPath, MOVEFILE_REPLACE_EXISTING);
    g_LogBytesWritten = 0;
    g_LogCapNoted     = false;
    ReleaseSRWLockExclusive(&g_LogLock);
}

static void LogMsg(const char* fmt, ...) {
    if (!fmt) return;
    const bool isCrash = (strncmp(fmt, "[CRASH]", 7) == 0);

    bool locked = false;
    if (isCrash) {
        locked = (TryAcquireSRWLockExclusive(&g_LogLock) != 0);
    } else {
        AcquireSRWLockExclusive(&g_LogLock);
        locked = true;
    }

    if (!isCrash && g_LogBytesWritten >= kLogMaxBytes) {
        if (!g_LogCapNoted) {
            g_LogCapNoted = true;
            wchar_t path[MAX_PATH] = {};
            if (GetSiblingPath(L"ed_cyrillic_font.log", path)) {
                FILE* f = nullptr;
                if (_wfopen_s(&f, path, L"a") == 0 && f) {
                    fputs("[log] Session log cap (512 KB) reached; suppressing further non-crash messages.\n", f);
                    fclose(f);
                }
            }
        }
        if (locked) ReleaseSRWLockExclusive(&g_LogLock);
        return;
    }

    wchar_t path[MAX_PATH] = {};
    if (GetSiblingPath(L"ed_cyrillic_font.log", path)) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"a") == 0 && f) {
            va_list ap;
            va_start(ap, fmt);
            int n = vfprintf(f, fmt, ap);
            va_end(ap);
            fputc('\n', f);
            fclose(f);
            if (n > 0) g_LogBytesWritten += static_cast<size_t>(n) + 1;
        }
    }

    if (locked) ReleaseSRWLockExclusive(&g_LogLock);
}

// ============================================================================
// Arena allocator + C++20 zero-allocation transparent lookup maps (ed_loc_core.h)
// ============================================================================
using edloc::PatchedText;
using edloc::TransparentStrHash;
using edloc::TransparentStrEq;
using edloc::LocArena;

static LocArena         g_LocArena;
static LocArena         g_EnArena;
static LocArena         g_RuArena;
static SRWLOCK          g_PatchDataLock = SRWLOCK_INIT;
static edloc::LocPatchMap g_LocPatches;
static edloc::LocPatchMap g_EnPatches;
static edloc::LocPatchMap g_RuPatches;
static edloc::RawPatchMap g_RawPatches;
static volatile LONG    g_EnPackLoaded = 0;
static volatile LONG    g_RuPackLoaded = 0;

// Custom EN-style Cyrillic font pack (ed_custom_fonts.gfx) & optional file availability
static std::vector<uint8_t> g_CustomFontGfxBytes;
static bool                 g_CustomFontsActive  = false;
static bool                 g_FontFixActive      = true;
static bool                 g_HasCustomFontsFile = false;
static bool                 g_HasEnPackFile      = false;
static bool                 g_HasRuPackFile      = false;

static bool SiblingFileExists(const wchar_t* filename) {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(filename, path)) return false;
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void RefreshAvailableFiles() {
    g_HasCustomFontsFile = SiblingFileExists(L"ed_custom_fonts.gfx");
    g_HasEnPackFile      = SiblingFileExists(L"ed_loc_en.bin");
    g_HasRuPackFile      = SiblingFileExists(L"ed_loc_ru.bin");
}

// Runtime toggles & auto-RU client detection (persisted in ed_loc_config.ini)
static volatile LONG g_ClientIsRussian   = -1; // -1=unknown, 0=non-RU, 1=RU
static volatile LONG g_CfgEnableLoc      = 1;  // :txt localization patch
static volatile LONG g_CfgEnableRaw      = 1;  // 3D TextMesh + AS3 TextField raw patch
static volatile LONG g_CfgAutoRuOnly     = 1;  // auto-disable RU text patches on non-RU client
static volatile LONG g_CfgClampFov       = 1;  // curved-edge depth compensation for high FOV (keeps world FOV intact)
static volatile LONG g_CfgUiLangEn       = 0;  // 0=RU, 1=EN (auto-matched to client unless explicit)
static bool          g_CfgUiLangExplicit = false;
static volatile LONG g_CfgCustomFonts    = 0;  // 0=off (Hypatia Sans Pro fallback), 1=use ed_custom_fonts.gfx (Telegrama+EuroCaps+Play/Jura) if present
static volatile LONG g_CfgDisableFontFix = 0;  // 1=disable Cyrillic/square font replacement (keep stock game fonts, requires restart)
static volatile LONG g_CfgEnKeyHints     = 1;  // 1=force EN-US (0x0409) keybind hint labels regardless of active keyboard layout
static volatile LONG g_CfgOverlayLang    = 0;  // 0=Auto (client/OS lang), 1=RU, 2=EN
static volatile LONG g_CfgDebugDump      = 0;  // 1=dump unique unpatched ASCII raw/3D strings to ed_raw_dump.log
static float         g_UiCurveDeltaZ     = 0.15f; // curved panel edge offset (ui_fov_curve in ed_loc_config.ini)
static volatile LONG g_OverlayVisible  = 0; // starts hidden; press F6 to open (captures input exclusively)
static int           g_OverlayX        = 16;
static int           g_OverlayY        = 16;
static int           g_OverlayHotkeyVk     = VK_F6; // default F6 (configurable via hotkey_vk in ed_loc_config.ini)
static int           g_LoadedConfigVersion = 0;     // 0=legacy/absent, ED_FIX_CFG_VER=current
static volatile LONG g_HooksInstalled      = 0;
static constexpr LONG kHooksTotal          = 15;
static HWND          g_OverlayHwnd         = nullptr;
static HWND          g_ToastHwnd           = nullptr;
static HANDLE        g_OverlayThread       = nullptr;
static HWND          g_GameHwnd            = nullptr;
static char          g_ExeVersionStr[64]   = "unknown";

// Dynamic plugin manager (ed_plugin_loader.h)
static edplug::PluginManager                 g_PluginMgr;
static std::unordered_map<std::string, bool> g_PluginEnabledCfg;
static std::unordered_map<std::string, int>  g_PluginHotkeys;
static std::unordered_map<std::string, bool> g_PluginHkWasDown;
static volatile LONG                         g_PluginsDiscovered = 0;
static SRWLOCK                               g_PluginDiscoverLock = SRWLOCK_INIT;

struct TrackedLocEntry {
    uint64_t    origPtr = 0;
    std::string key;
};
static SRWLOCK g_TrackedLock = SRWLOCK_INIT;
static std::unordered_map<ResourceEntry*, TrackedLocEntry> g_TrackedEntries;

static edloc::LocPolicy CurrentLocPolicy() {
    edloc::LocPolicy p{};
    p.clientIsRussian = (g_ClientIsRussian != 0);
    p.enableLoc       = (g_CfgEnableLoc != 0);
    p.enableRaw       = (g_CfgEnableRaw != 0);
    p.autoRuOnly      = (g_CfgAutoRuOnly != 0);
    p.uiLangEn        = (g_CfgUiLangEn != 0);
    p.uiLangExplicit  = g_CfgUiLangExplicit;
    return p;
}

static bool IsLocActive() { return edloc::IsLocActive(CurrentLocPolicy()); }
static bool IsRawActive() { return edloc::IsRawActive(CurrentLocPolicy()); }

static bool IsOverlayRussian() {
    const LONG mode = g_CfgOverlayLang;
    if (mode == 1) return true;
    if (mode == 2) return false;
    const LONG isRu = g_ClientIsRussian;
    if (isRu == 1) return true;
    if (isRu == 0) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
}

static void SaveOverlayConfig() {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_loc_config.ini", path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") == 0 && f) {
        fprintf(f, "config_version=%d\n", ED_FIX_CFG_VER);
        fprintf(f, "enable_loc=%ld\n", g_CfgEnableLoc);
        fprintf(f, "enable_raw=%ld\n", g_CfgEnableRaw);
        fprintf(f, "auto_ru_only=%ld\n", g_CfgAutoRuOnly);
        fprintf(f, "ui_fov_fix=%ld\n", g_CfgClampFov);
        fprintf(f, "ui_fov_curve=%.3f\n", g_UiCurveDeltaZ);
        fprintf(f, "ui_lang_en=%ld\n", g_CfgUiLangEn);
        fprintf(f, "custom_fonts=%ld\n", g_CfgCustomFonts);
        fprintf(f, "disable_font_fix=%ld\n", g_CfgDisableFontFix);
        fprintf(f, "en_key_hints=%ld\n", g_CfgEnKeyHints);
        fprintf(f, "overlay_lang=%ld\n", g_CfgOverlayLang);
        fprintf(f, "debug_dump=%ld\n", g_CfgDebugDump);
        fprintf(f, "overlay_x=%d\n", g_OverlayX);
        fprintf(f, "overlay_y=%d\n", g_OverlayY);
        fprintf(f, "hotkey_vk=%d\n", g_OverlayHotkeyVk);
        for (const auto& kv : g_PluginEnabledCfg) {
            fprintf(f, "plugin_%s=%d\n", kv.first.c_str(), kv.second ? 1 : 0);
        }
        for (const auto& kv : g_PluginHotkeys) {
            if (kv.second >= 8 && kv.second <= 254) {
                fprintf(f, "hotkey_plugin_%s=%d\n", kv.first.c_str(), kv.second);
            }
        }
        fclose(f);
    }
}

static void LoadOverlayConfig() {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_loc_config.ini", path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        float fv = 0.0f;
        char sv[16] = {};
        if (sscanf_s(line, "config_version=%d", &v) == 1) g_LoadedConfigVersion = v;
        else if (sscanf_s(line, "enable_loc=%d", &v) == 1) g_CfgEnableLoc = v ? 1 : 0;
        else if (sscanf_s(line, "enable_raw=%d", &v) == 1) g_CfgEnableRaw = v ? 1 : 0;
        else if (sscanf_s(line, "auto_ru_only=%d", &v) == 1) g_CfgAutoRuOnly = v ? 1 : 0;
        else if (sscanf_s(line, "ui_fov_fix=%d", &v) == 1) g_CfgClampFov = v ? 1 : 0;
        else if (sscanf_s(line, "ui_fov_curve=%f", &fv) == 1 && fv >= 0.0f && fv <= 0.6f) g_UiCurveDeltaZ = fv;
        else if (sscanf_s(line, "ui_lang_en=%d", &v) == 1) { g_CfgUiLangEn = v ? 1 : 0; g_CfgUiLangExplicit = true; }
        else if (sscanf_s(line, "custom_fonts=%d", &v) == 1) g_CfgCustomFonts = v ? 1 : 0;
        else if (sscanf_s(line, "disable_font_fix=%d", &v) == 1) g_CfgDisableFontFix = v ? 1 : 0;
        else if (sscanf_s(line, "en_key_hints=%d", &v) == 1) g_CfgEnKeyHints = v ? 1 : 0;
        else if (sscanf_s(line, "overlay_lang=%d", &v) == 1 && v >= 0 && v <= 2) g_CfgOverlayLang = v;
        else if (sscanf_s(line, "overlay_lang=%15s", sv, static_cast<unsigned>(sizeof(sv))) == 1) {
            if (_stricmp(sv, "auto") == 0) g_CfgOverlayLang = 0;
            else if (_stricmp(sv, "ru") == 0) g_CfgOverlayLang = 1;
            else if (_stricmp(sv, "en") == 0) g_CfgOverlayLang = 2;
        }
        else if (strncmp(line, "plugin_", 7) == 0) {
            std::string pid;
            bool pEn = true;
            if (edloc::ParsePluginConfigLine(line, pid, pEn)) {
                g_PluginEnabledCfg[pid] = pEn;
            }
        }
        else if (strncmp(line, "hotkey_plugin_", 14) == 0) {
            const char* eq = strchr(line + 14, '=');
            if (eq && eq > line + 14) {
                std::string pid(line + 14, static_cast<size_t>(eq - (line + 14)));
                const int vk = atoi(eq + 1);
                if (vk >= 8 && vk <= 254) {
                    g_PluginHotkeys[pid] = vk;
                }
            }
        }
        else if (sscanf_s(line, "debug_dump=%d", &v) == 1) g_CfgDebugDump = v ? 1 : 0;
        else if (sscanf_s(line, "overlay_x=%d", &v) == 1) g_OverlayX = v;
        else if (sscanf_s(line, "overlay_y=%d", &v) == 1) g_OverlayY = v;
        else if (sscanf_s(line, "hotkey_vk=%d", &v) == 1 && v >= 8 && v <= 254) g_OverlayHotkeyVk = v;
    }
    fclose(f);
}

static bool EnsureEnPackLoaded();
static bool EnsureRuPackLoaded();

static void ApplyLocActiveState() {
    const edloc::LocPolicy pol = CurrentLocPolicy();
    if (pol.uiLangEn && pol.clientIsRussian)  EnsureEnPackLoaded();
    if (!pol.uiLangEn && !pol.clientIsRussian) EnsureRuPackLoaded();
    AcquireSRWLockShared(&g_PatchDataLock);
    AcquireSRWLockShared(&g_TrackedLock);
    for (const auto& kv : g_TrackedEntries) {
        ResourceEntry* entry = kv.first;
        const PatchedText* ov = edloc::ResolveLocOverride(pol, kv.second.key, g_LocPatches, g_EnPatches, g_RuPatches);
        const uint64_t targetPtr = ov ? reinterpret_cast<uint64_t>(ov) : kv.second.origPtr;
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&entry->data_ptr),
                              static_cast<LONG64>(targetPtr));
    }
    ReleaseSRWLockShared(&g_TrackedLock);
    ReleaseSRWLockShared(&g_PatchDataLock);
}

static void RefreshOverlayUi() {
    HWND h = g_OverlayHwnd;
    if (h) InvalidateRect(h, nullptr, FALSE);
}

static void LoadRawPatchJson() {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_raw_patch.json", path)) return;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz <= 0) {
        fclose(f);
        return;
    }
    std::string buf(static_cast<size_t>(fsz), '\0');
    fread(buf.data(), 1, static_cast<size_t>(fsz), f);
    fclose(f);

    const size_t count = edloc::ParseJsonStringMap(buf, [](const std::string& k, const std::string& v) {
        g_RawPatches[k] = v;
    });
    LogMsg("[raw] Loaded %zu exact-match overrides from ed_raw_patch.json", count);
}

static void InsertLocPatch(const char* keyData, size_t keyLen, const char* valData, size_t valLen) {
    edloc::InsertLocPatch(g_LocArena, g_LocPatches, keyData, keyLen, valData, valLen);
}

static bool LoadLocBinaryFile(const wchar_t* filename) {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(filename, path)) return false;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz < 12) {
        fclose(f);
        return false;
    }

    std::vector<uint8_t> buf(static_cast<size_t>(fsz));
    if (fread(buf.data(), 1, buf.size(), f) != buf.size()) {
        fclose(f);
        return false;
    }
    fclose(f);

    size_t loaded = 0;
    if (!edloc::ParseEdlpBuffer(buf.data(), buf.size(), g_LocArena, g_LocPatches, &loaded)) {
        return false;
    }
    LogMsg("[loc] Loaded %zu patched strings from binary pack %ls", loaded, filename);
    return true;
}

static bool LoadEdlpPackLocked(const wchar_t* filename, LocArena& arena,
                               edloc::LocPatchMap& outMap, const char* logTag) {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(filename, path)) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return false;

    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz >= 12) {
        std::vector<uint8_t> buf(static_cast<size_t>(fsz));
        if (fread(buf.data(), 1, buf.size(), f) == buf.size()) {
            size_t loaded = 0;
            if (edloc::ParseEdlpBuffer(buf.data(), buf.size(), arena, outMap, &loaded)) {
                LogMsg("[%s] Loaded %zu UI strings from %ls", logTag, loaded, filename);
            }
        }
    }
    fclose(f);
    return !outMap.empty();
}

static bool EnsureEnPackLoaded() {
    if (g_EnPackLoaded) return !g_EnPatches.empty();
    AcquireSRWLockExclusive(&g_PatchDataLock);
    if (!g_EnPackLoaded) {
        LoadEdlpPackLocked(L"ed_loc_en.bin", g_EnArena, g_EnPatches, "loc-en");
        InterlockedExchange(&g_EnPackLoaded, 1);
    }
    bool ok = !g_EnPatches.empty();
    ReleaseSRWLockExclusive(&g_PatchDataLock);
    return ok;
}

static bool EnsureRuPackLoaded() {
    if (g_RuPackLoaded) return !g_RuPatches.empty();
    AcquireSRWLockExclusive(&g_PatchDataLock);
    if (!g_RuPackLoaded) {
        LoadEdlpPackLocked(L"ed_loc_ru.bin", g_RuArena, g_RuPatches, "loc-ru");
        InterlockedExchange(&g_RuPackLoaded, 1);
    }
    bool ok = !g_RuPatches.empty();
    ReleaseSRWLockExclusive(&g_PatchDataLock);
    return ok;
}

static void LoadCustomFontGfx() {
    if (!g_FontFixActive || !g_CfgCustomFonts) return;
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_custom_fonts.gfx", path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz >= 16) {
        g_CustomFontGfxBytes.resize(static_cast<size_t>(fsz));
        if (fread(g_CustomFontGfxBytes.data(), 1, g_CustomFontGfxBytes.size(), f) == g_CustomFontGfxBytes.size() &&
            memcmp(g_CustomFontGfxBytes.data(), "CFX", 3) == 0) {
            g_CustomFontsActive = true;
            LogMsg("[font] Loaded ed_custom_fonts.gfx (%zu bytes, EN-style Telegrama+EuroCaps+Play/Jura)",
                   g_CustomFontGfxBytes.size());
        } else {
            g_CustomFontGfxBytes.clear();
        }
    }
    fclose(f);
}

static bool LoadLocJsonFile(const wchar_t* filename) {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(filename, path)) return false;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz <= 0) {
        fclose(f);
        return false;
    }
    std::string buf(static_cast<size_t>(fsz), '\0');
    fread(buf.data(), 1, static_cast<size_t>(fsz), f);
    fclose(f);

    // Pre-size map & arena for large JSON files (avoids rehashes & heap fragmentation)
    if (buf.size() > 65536) {
        g_LocPatches.reserve(g_LocPatches.size() + buf.size() / 80 + 64);
        g_LocArena.ReserveHint(buf.size());
    }

    const size_t count = edloc::ParseJsonStringMap(buf, [](const std::string& rawKey, const std::string& val) {
        std::string key = rawKey;
        for (char& ch : key) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 0x20);
        }
        InsertLocPatch(key.data(), key.size(), val.data(), val.size());
    });
    LogMsg("[loc] Loaded %zu patched strings from %ls", count, filename);
    return count > 0;
}

static void LoadLocPatchJson() {
    // Layered loading:
    // 1) Optional full translation pack (fast binary ed_loc_base.bin, or fallback ed_loc_base.json)
    if (!LoadLocBinaryFile(L"ed_loc_base.bin")) {
        LoadLocJsonFile(L"ed_loc_base.json");
    }
    // 2) Manual overrides on top (ed_loc_patch.json)
    LoadLocJsonFile(L"ed_loc_patch.json");
}

// ============================================================================
// Pattern scanning & x64 15-byte detour helper
// ============================================================================
struct TextSection {
    uint8_t* start = nullptr;
    size_t   size  = 0;
};

static TextSection GetTextSection(HMODULE mod) {
    TextSection res{};
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos  = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return res;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return res;

    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (memcmp(sec->Name, ".text", 5) == 0) {
            res.start = base + sec->VirtualAddress;
            res.size  = sec->Misc.VirtualSize;
            break;
        }
    }
    return res;
}

static uint8_t* FindPattern(const TextSection& ts, const int16_t* pat, size_t patLen) {
    if (!ts.start || ts.size < patLen) return nullptr;
    const uint8_t b0 = static_cast<uint8_t>(pat[0]);
    const uint8_t b1 = static_cast<uint8_t>(pat[1]);
    const uint8_t b2 = static_cast<uint8_t>(pat[2]);

    for (size_t i = 0; i + patLen <= ts.size; ++i) {
        if (ts.start[i] != b0 || ts.start[i + 1] != b1 || ts.start[i + 2] != b2)
            continue;
        bool ok = true;
        for (size_t j = 3; j < patLen; ++j) {
            if (pat[j] >= 0 && ts.start[i + j] != static_cast<uint8_t>(pat[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return ts.start + i;
    }
    return nullptr;
}

static void WriteAbsJmp(uint8_t* dst, void* target) {
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = 0x00;
    dst[3] = 0x00;
    dst[4] = 0x00;
    dst[5] = 0x00;
    uint64_t addr = reinterpret_cast<uint64_t>(target);
    memcpy(dst + 6, &addr, 8);
}

struct DetourN {
    uint8_t* target = nullptr;
    uint8_t* trampoline = nullptr;
    uint8_t  origBytes[24] = {};
    size_t   patchLen = 15;
    LONG     restored = 0;

    bool Install(uint8_t* targetAddr, void* hookFn, size_t len = 15) {
        if (len < 14 || len > sizeof(origBytes)) return false;
        target = targetAddr;
        patchLen = len;
        trampoline = reinterpret_cast<uint8_t*>(
            VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!trampoline) return false;

        memcpy(origBytes, target, patchLen);
        memcpy(trampoline, origBytes, patchLen);
        WriteAbsJmp(trampoline + patchLen, target + patchLen);

        DWORD oldProt = 0;
        if (!VirtualProtect(target, patchLen, PAGE_EXECUTE_READWRITE, &oldProt))
            return false;

        WriteAbsJmp(target, hookFn);
        for (size_t i = 14; i < patchLen; ++i) target[i] = 0x90; // nop

        VirtualProtect(target, patchLen, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), target, patchLen);
        return true;
    }

    void Restore() {
        if (!target) return;
        if (InterlockedExchange(&restored, 1) != 0) return;
        DWORD oldProt = 0;
        if (VirtualProtect(target, patchLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            memcpy(target, origBytes, patchLen);
            VirtualProtect(target, patchLen, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), target, patchLen);
        }
    }
};
using Detour15 = DetourN;

// ============================================================================
// Hook 1: RegisterScaleformLanguageData (0x14453E910 in 4.4.2.1)
// ============================================================================
using RegisterFn = void(__fastcall*)(ScaleformLanguageData*);
static Detour15   g_FontDetour;
static RegisterFn g_OrigRegister = nullptr;

static void __fastcall Hook_RegisterScaleformLanguageData(ScaleformLanguageData* orig) {
    const char* origLib = (orig && orig->font_libs && orig->num_font_libs > 0 && orig->font_libs[0])
                              ? orig->font_libs[0]
                              : "<null>";
    const bool isRu = (_stricmp(origLib, "fonts_cyrillic") == 0);
    InterlockedExchange(&g_ClientIsRussian, isRu ? 1 : 0);
    if (!g_CfgUiLangExplicit) {
        InterlockedExchange(&g_CfgUiLangEn, isRu ? 0 : 1);
    }

    if (!g_FontFixActive) {
        LogMsg("[font] RegisterScaleformLanguageData: orig lib=%s (client=%s) -> stock fonts (disable_font_fix=1)",
               origLib, isRu ? "RU" : "non-RU");
        g_OrigRegister(orig);
    } else if (g_CustomFontsActive) {
        LogMsg("[font] RegisterScaleformLanguageData: orig lib=%s (client=%s) -> ed_custom_fonts.gfx (Euro Caps + Telegrama Render + Sintony/Play)",
               origLib, isRu ? "RU" : "non-RU");
        g_OrigRegister(&g_CustomFontLangData);
    } else {
        LogMsg("[font] RegisterScaleformLanguageData: orig lib=%s (client=%s, libs=%u, maps=%u) -> fonts_cyrillic / Hypatia Sans Pro",
               origLib, isRu ? "RU" : "non-RU",
               orig ? orig->num_font_libs : 0,
               orig ? orig->num_font_maps : 0);
        g_OrigRegister(&g_CyrillicLangData);
    }

    // Re-evaluate auto_ru_only now that client language is known
    ApplyLocActiveState();
    RefreshOverlayUi();

    // One-shot registration; restore original .text bytes immediately
    g_FontDetour.Restore();
    LogMsg("[font] Restored original 15 bytes at %p", g_FontDetour.target);
}

// ============================================================================
// Hook 5: 3D TextMesh Cyrillic fix (Odyssey concourse terminals, ship/carrier screens)
//  1) Maps 'Ь'/'ь' (U+042C/U+044C) -> 0xCB -> cell 85 in TextMesh lookup tables
//  2) Injects native Euro Caps 'Ь' (BC4 block copy from cell 81 'Ы') into cell 85
//     of 1024x2048 BC4_UNORM 3D font atlases via ID3D11Device::CreateTexture2D
//  3) Patches DefaultExtendedCharacterSet:kerning to add missing 'П' & 'Ь' and
//     fix wide-gap Cyrillic kerning ('Б', 'З', 'К', 'Ч', 'Э', 'Я')
// ============================================================================
#pragma pack(push, 8)
struct TextMeshUtf8Entry {
    uint16_t utf8_be;
    uint8_t  mapped;
    uint8_t  pad;
};

struct KerningEntry {
    const char* utf8;
    float       left;
    float       right;
};

struct KerningResource {
    float         defaultKerning; // +0x00
    uint32_t      pad0;           // +0x04
    KerningEntry* entries;        // +0x08
    uint32_t      entryCount;     // +0x10
    uint32_t      pad1;           // +0x14
    void*         widths;         // +0x18
    uint32_t      widthCount;     // +0x20
    uint32_t      isExtended;     // +0x24
};

struct D3D11_TEX2D_DESC_MIN {
    uint32_t Width;
    uint32_t Height;
    uint32_t MipLevels;
    uint32_t ArraySize;
    uint32_t Format; // DXGI_FORMAT_BC4_UNORM = 80
    uint32_t SampleCount;
    uint32_t SampleQuality;
    uint32_t Usage;
    uint32_t BindFlags;
    uint32_t CPUAccessFlags;
    uint32_t MiscFlags;
};

struct D3D11_SUBRES_DATA_MIN {
    const void* pSysMem;
    uint32_t    SysMemPitch;
    uint32_t    SysMemSlicePitch;
};
#pragma pack(pop)

static_assert(sizeof(D3D11_TEX2D_DESC_MIN) == 44, "D3D11_TEX2D_DESC_MIN must be 44 bytes");
static_assert(sizeof(D3D11_SUBRES_DATA_MIN) == 16, "D3D11_SUBRES_DATA_MIN must be 16 bytes");

static uint8_t*           g_CharToCellTable = nullptr; // 256-byte table (0x145f9d2e0)
static TextMeshUtf8Entry* g_Utf8ToByteTable = nullptr; // 128-entry table (0x145f9d3e0), count at +0x300
static volatile LONG      g_TextMeshTablesPatched = 0;
static KerningEntry       g_PatchedKerning[264] = {};
static volatile LONG      g_KerningPatched = 0;

static void PatchTextMeshTablesOnce() {
    if (!g_CharToCellTable || !g_Utf8ToByteTable) return;
    if (InterlockedCompareExchange(&g_TextMeshTablesPatched, 1, 0) != 0) return;

    auto* countPtr = reinterpret_cast<uint32_t*>(
        reinterpret_cast<uint8_t*>(g_Utf8ToByteTable) + 0x300);
    uint32_t cnt = *countPtr;

    // Verify CRT static initializers have populated both tables
    if (g_CharToCellTable['A'] != 0 || g_CharToCellTable['Z'] != 25 ||
        cnt < 50 || cnt > 122) {
        InterlockedExchange(&g_TextMeshTablesPatched, 0);
        return;
    }

    if (g_CharToCellTable[0xCB] == 0xFF) {
        g_CharToCellTable[0xCB] = 85; // Row 10, Col 5 ('Ь')
    }
    if (g_CharToCellTable[0xCC] == 0xFF) {
        g_CharToCellTable[0xCC] = 86; // Row 10, Col 6 ('Ъ')
    }
    g_Utf8ToByteTable[cnt]     = { 0xD0AC, 0xCB, 0 }; // 'Ь'
    g_Utf8ToByteTable[cnt + 1] = { 0xD18C, 0xCB, 0 }; // 'ь'
    g_Utf8ToByteTable[cnt + 2] = { 0xD0AA, 0xCC, 0 }; // 'Ъ'
    g_Utf8ToByteTable[cnt + 3] = { 0xD18A, 0xCC, 0 }; // 'ъ'
    *countPtr = cnt + 4;

    LogMsg("[textmesh] Patched UTF-8->byte (%u->%u) and char->cell (0xCB->85 'Ь', 0xCC->86 'Ъ')",
           cnt, cnt + 4);
}

static void PatchKerningResourceIfNeeded(ResourceEntry* entry) {
    if (!entry) return;
    uint64_t rawPtr = entry->data_ptr;
    if (rawPtr == 0 || (rawPtr & 3ULL) != 0) return;

    PatchTextMeshTablesOnce();

    auto* res = reinterpret_cast<KerningResource*>(rawPtr);
    if (!res->entries || res->entries == g_PatchedKerning) return;
    if (res->entryCount < 200 || res->entryCount > 256) return;
    if (InterlockedCompareExchange(&g_KerningPatched, 1, 0) != 0) return;

    const uint32_t origCount = res->entryCount;
    memcpy(g_PatchedKerning, res->entries, origCount * sizeof(KerningEntry));

    // Tune Cyrillic kerning against actual atlas leftPad (all glyphs are right-aligned in 128x128 cells,
    // reference 'M' has leftPad=29 -> kerning=0.00):
    // fixes both wide gaps (Б, З, К, Ч, Э, Я) and overlaps on wide letters (Ю, Щ, Ш, Ж, Д)
    for (uint32_t i = 0; i < origCount; ++i) {
        const char* u = g_PatchedKerning[i].utf8;
        if (!u) continue;
        if (strcmp(u, "\xD0\x91") == 0) { // Б (leftPad=70, was -0.10)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.24f;
        } else if (strcmp(u, "\xD0\x94") == 0) { // Д (leftPad=42, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.09f;
        } else if (strcmp(u, "\xD0\x96") == 0) { // Ж (leftPad=34, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.03f;
        } else if (strcmp(u, "\xD0\x97") == 0) { // З (leftPad=67, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.23f;
        } else if (strcmp(u, "\xD0\x9A") == 0) { // К (leftPad=68, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.24f;
        } else if (strcmp(u, "\xD0\xA7") == 0) { // Ч (leftPad=64, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.22f;
        } else if (strcmp(u, "\xD0\xA8") == 0) { // Ш (leftPad=33, was -0.10)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.02f;
        } else if (strcmp(u, "\xD0\xA9") == 0) { // Щ (leftPad=24, was -0.10)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = +0.04f;
        } else if (strcmp(u, "\xD0\xAD") == 0) { // Э (leftPad=63, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.21f;
        } else if (strcmp(u, "\xD0\xAE") == 0) { // Ю (leftPad=27, was -0.15 -> overlapped previous char!)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = +0.02f;
        } else if (strcmp(u, "\xD0\xAF") == 0) { // Я (leftPad=63, was -0.18)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.21f;
        }
    }

    // Append missing 'П' (leftPad=57), 'Ь' (leftPad=70), and 'Ъ' (leftPad~56)
    g_PatchedKerning[origCount]     = { "\xD0\x9F", -0.17f, -0.17f }; // П
    g_PatchedKerning[origCount + 1] = { "\xD0\xAC", -0.24f, -0.24f }; // Ь
    g_PatchedKerning[origCount + 2] = { "\xD0\xAA", -0.17f, -0.17f }; // Ъ

    res->entries    = g_PatchedKerning;
    res->entryCount = origCount + 3;

    LogMsg("[textmesh] Patched DefaultExtendedCharacterSet:kerning (%u->%u entries)",
           origCount, res->entryCount);
}

using CreateTexture2DFn = HRESULT(STDMETHODCALLTYPE*)(
    void* pDev, const D3D11_TEX2D_DESC_MIN* pDesc,
    const D3D11_SUBRES_DATA_MIN* pInit, void** ppTex);
using D3D11CreateDeviceFn = HRESULT(WINAPI*)(
    void* pAdapter, uint32_t DriverType, HMODULE Software, uint32_t Flags,
    const uint32_t* pFeatureLevels, uint32_t FeatureLevels, uint32_t SDKVersion,
    void** ppDevice, uint32_t* pFeatureLevel, void** ppImmediateContext);

static D3D11CreateDeviceFn g_OrigD3D11CreateDevice = nullptr;
static CreateTexture2DFn   g_OrigCreateTexture2D   = nullptr;
static void**              g_HookedDeviceVtbl      = nullptr;

// Hook 5b: TextMesh UTF-8 -> single-byte encoder (0x142881240 in 4.4.2.1)
// Translates hardcoded English 3D TextMesh strings (e.g. Carrier Jump wall display)
// via ed_raw_patch.json and logs unseen jump-related TextMesh strings once.
using TextMeshEncodeFn = CobraString**(__fastcall*)(CobraString** outStr, CobraString** inStr);
static Detour15         g_TextMeshEncodeDetour;
static TextMeshEncodeFn g_OrigTextMeshEncode = nullptr;
static SRWLOCK          g_SeenTmStrLock = SRWLOCK_INIT;
static std::unordered_set<std::string> g_SeenTmStr;
static SRWLOCK          g_RawDumpLock   = SRWLOCK_INIT;
static std::unordered_set<std::string> g_RawDumpSeen;

static void DumpUnpatchedRawString(const char* srcTag, std::string_view sv) {
    if (!g_CfgDebugDump) return;
    if (sv.size() < 3 || sv.size() > 200) return;
    if (sv[0] == '<') return;
    size_t letters = 0;
    for (char ch : sv) {
        unsigned char u = static_cast<unsigned char>(ch);
        if (u >= 0x80) return; // already non-ASCII (e.g. Cyrillic)
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) ++letters;
    }
    if (letters < 2) return;

    std::string key;
    key.reserve(sv.size() + 12);
    key.append(srcTag);
    key.push_back(':');
    key.append(sv);

    bool isNew = false;
    AcquireSRWLockExclusive(&g_RawDumpLock);
    if (g_RawDumpSeen.size() < 2048) {
        isNew = g_RawDumpSeen.emplace(std::move(key)).second;
    }
    ReleaseSRWLockExclusive(&g_RawDumpLock);
    if (!isNew) return;

    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_raw_dump.log", path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a") == 0 && f) {
        fprintf(f, "[%s] ", srcTag);
        for (char ch : sv) {
            if (ch == '\r') fputs("\\r", f);
            else if (ch == '\n') fputs("\\n", f);
            else if (ch == '\t') fputs("\\t", f);
            else fputc(ch, f);
        }
        fputc('\n', f);
        fclose(f);
    }
}

static CobraString** __fastcall Hook_TextMeshEncode(CobraString** outStr, CobraString** inStr) {
    if (inStr && *inStr && IsRawActive()) {
        CobraString* s = *inStr;
        if (s->len > 2 && s->len < 256) {
            std::string_view sv(s->chars, static_cast<size_t>(s->len));
            std::string matchedVal;
            bool found = false;
            AcquireSRWLockShared(&g_PatchDataLock);
            if (!g_RawPatches.empty()) {
                auto it = g_RawPatches.find(sv);
                char upperBuf[256];
                bool hasLower = false;
                if (it == g_RawPatches.end()) {
                    for (size_t i = 0; i < sv.size(); ++i) {
                        char ch = sv[i];
                        if (ch >= 'a' && ch <= 'z') {
                            upperBuf[i] = static_cast<char>(ch - 0x20);
                            hasLower = true;
                        } else {
                            upperBuf[i] = ch;
                        }
                    }
                    if (hasLower) {
                        it = g_RawPatches.find(std::string_view(upperBuf, sv.size()));
                    }
                }
                if (it != g_RawPatches.end() && it->second.size() < 480) {
                    matchedVal = it->second;
                    found = true;
                } else {
                    if (g_CfgDebugDump) DumpUnpatchedRawString("textmesh", sv);
                    std::string_view up(hasLower ? upperBuf : sv.data(), sv.size());
                    if (up.find("PHASE") != std::string_view::npos ||
                        up.find("JUMP") != std::string_view::npos ||
                        up.find("LOCKDOWN") != std::string_view::npos ||
                        up.find("PORTAL") != std::string_view::npos ||
                        up.find("HYPER") != std::string_view::npos ||
                        up.find("DEPART") != std::string_view::npos) {
                        std::string logKey = std::string("tm:") + std::string(sv);
                        bool isNew = false;
                        AcquireSRWLockExclusive(&g_SeenTmStrLock);
                        isNew = g_SeenTmStr.emplace(logKey).second;
                        ReleaseSRWLockExclusive(&g_SeenTmStrLock);
                        if (isNew) {
                            LogMsg("[textmesh-str] Unpatched 3D string: '%.*s'",
                                   static_cast<int>(sv.size()), sv.data());
                        }
                    }
                }
            }
            ReleaseSRWLockShared(&g_PatchDataLock);

            if (found) {
                alignas(8) uint8_t fakeBuf[512];
                auto* fake = reinterpret_cast<CobraString*>(fakeBuf);
                fake->len = matchedVal.size();
                fake->cap = matchedVal.size();
                fake->refcount = 1;
                memcpy(fake->chars, matchedVal.data(), matchedVal.size());
                fake->chars[matchedVal.size()] = '\0';
                CobraString* pFake = fake;
                return g_OrigTextMeshEncode(outStr, &pFake);
            }
        }
    }
    return g_OrigTextMeshEncode(outStr, inStr);
}

static void DecodeBc4Block(const uint8_t* blk, uint8_t out16[16]) {
    const uint8_t r0 = blk[0];
    const uint8_t r1 = blk[1];
    uint8_t pal[8];
    pal[0] = r0;
    pal[1] = r1;
    if (r0 > r1) {
        for (int i = 0; i < 6; ++i)
            pal[2 + i] = static_cast<uint8_t>(((6 - i) * r0 + (1 + i) * r1) / 7);
    } else {
        for (int i = 0; i < 4; ++i)
            pal[2 + i] = static_cast<uint8_t>(((4 - i) * r0 + (1 + i) * r1) / 5);
        pal[6] = 0;
        pal[7] = 255;
    }
    uint64_t bits = 0;
    memcpy(&bits, blk + 2, 6);
    for (int i = 0; i < 16; ++i) {
        out16[i] = pal[(bits >> (i * 3)) & 7];
    }
}

static void EncodeBc4Block(const uint8_t in16[16], uint8_t outBlk[8]) {
    uint8_t mn = 255, mx = 0;
    for (int i = 0; i < 16; ++i) {
        if (in16[i] < mn) mn = in16[i];
        if (in16[i] > mx) mx = in16[i];
    }
    if (mn == mx) {
        outBlk[0] = mx;
        outBlk[1] = mx;
        memset(outBlk + 2, 0, 6);
        return;
    }
    // r0 > r1 -> 8-level linear ramp: pal[0]=r0, pal[1]=r1, pal[2..7]=6..1/7
    outBlk[0] = mx;
    outBlk[1] = mn;
    uint8_t pal[8];
    pal[0] = mx;
    pal[1] = mn;
    for (int i = 0; i < 6; ++i) {
        pal[2 + i] = static_cast<uint8_t>(((6 - i) * mx + (1 + i) * mn + 3) / 7);
    }
    uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        int bestIdx = 0;
        int bestErr = 999;
        for (int k = 0; k < 8; ++k) {
            int err = static_cast<int>(in16[i]) - static_cast<int>(pal[k]);
            if (err < 0) err = -err;
            if (err < bestErr) {
                bestErr = err;
                bestIdx = k;
            }
        }
        bits |= (static_cast<uint64_t>(bestIdx) << (i * 3));
    }
    memcpy(outBlk + 2, &bits, 6);
}

static uint8_t Bc4BlockMaxPixel(const uint8_t* blk) {
    uint8_t px[16];
    DecodeBc4Block(blk, px);
    uint8_t mx = 0;
    for (int i = 0; i < 16; ++i) {
        if (px[i] > mx) mx = px[i];
    }
    return mx;
}

static bool IsEuroCaps3DFontAtlas(const D3D11_SUBRES_DATA_MIN& mip0) {
    if (!mip0.pSysMem || mip0.SysMemPitch < 256 * 8) return false;
    const auto* base = static_cast<const uint8_t*>(mip0.pSysMem);
    const uint32_t pitch = mip0.SysMemPitch;

    auto block = [&](uint32_t bx, uint32_t by) -> const uint8_t* {
        return base + static_cast<size_t>(by) * pitch + static_cast<size_t>(bx) * 8;
    };

    // Cell 81 ('Ы', row 10 col 1 -> bx0=32, by0=320): verify both 'Ь' stem (bx+13) and 'I' stem (bx+28) are bright
    if (Bc4BlockMaxPixel(block(32 + 13, 320 + 15)) < 180) return false;
    if (Bc4BlockMaxPixel(block(32 + 28, 320 + 15)) < 180) return false;

    // Cell 85 (row 10 col 5 -> bx0=160, by0=320): verify cell is empty (actual decoded pixels == 0)
    if (Bc4BlockMaxPixel(block(160 + 18, 320 + 15)) > 16) return false;
    if (Bc4BlockMaxPixel(block(160 + 25, 320 + 15)) > 16) return false;

    return true;
}

static HRESULT STDMETHODCALLTYPE Hook_CreateTexture2D(
    void* pDev, const D3D11_TEX2D_DESC_MIN* pDesc,
    const D3D11_SUBRES_DATA_MIN* pInit, void** ppTex) {

    if (pDesc && pInit &&
        pDesc->Width == 1024 && pDesc->Height == 2048 &&
        pDesc->Format == 80 /* DXGI_FORMAT_BC4_UNORM */ &&
        pDesc->ArraySize == 1 && pDesc->MipLevels >= 1 && pDesc->MipLevels <= 16 &&
        IsEuroCaps3DFontAtlas(pInit[0])) {

        D3D11_SUBRES_DATA_MIN modInit[16] = {};
        uint8_t* tmpBufs[6] = {};
        memcpy(modInit, pInit, pDesc->MipLevels * sizeof(D3D11_SUBRES_DATA_MIN));

        // Mip 0: exact raw BC4 block copy of 'Ь' part of cell 81 ('Ы', bx=12..26) -> cell 85 (bx=17..31)
        // plus synthesized native 'Ъ' (cell 85 + top-left bar) -> cell 86
        std::vector<uint8_t> cellImg(128 * 128, 0);
        std::vector<uint8_t> cellImgHard(128 * 128, 0);
        if (pInit[0].pSysMem) {
            const uint32_t pitch0 = pInit[0].SysMemPitch;
            const size_t sz0 = static_cast<size_t>(512) * pitch0;
            auto* buf0 = static_cast<uint8_t*>(malloc(sz0));
            if (buf0) {
                memcpy(buf0, pInit[0].pSysMem, sz0);
                const uint32_t src_bx0  = 1u * 32u;
                const uint32_t dst_bx0  = 5u * 32u; // cell 85 ('Ь')
                const uint32_t hard_bx0 = 6u * 32u; // cell 86 ('Ъ')
                const uint32_t by0      = 10u * 32u;
                for (uint32_t by = 0; by < 32; ++by) {
                    uint8_t* row = buf0 + static_cast<size_t>(by0 + by) * pitch0;
                    for (uint32_t bx = 12; bx < 27; ++bx) {
                        uint8_t* dstBlk = row + (dst_bx0 + bx + 5) * 8;
                        memcpy(dstBlk, row + (src_bx0 + bx) * 8, 8);
                    }
                    // Decode full 128x128 cell 85 for clean mipmap generation & 'Ъ' synthesis
                    for (uint32_t bx = 0; bx < 32; ++bx) {
                        uint8_t px[16];
                        DecodeBc4Block(row + (dst_bx0 + bx) * 8, px);
                        for (uint32_t py = 0; py < 4; ++py) {
                            for (uint32_t pxi = 0; pxi < 4; ++pxi) {
                                cellImg[(by * 4 + py) * 128 + (bx * 4 + pxi)] = px[py * 4 + pxi];
                            }
                        }
                    }
                }

                // Synthesize 'Ъ' in cellImgHard: copy 'Ь' and extend top bar 16 px left from stem
                cellImgHard = cellImg;
                uint32_t topY = 128, stemX = 128;
                for (uint32_t y = 8; y < 90; ++y) {
                    for (uint32_t x = 50; x < 100; ++x) {
                        if (cellImg[y * 128 + x] >= 160) {
                            if (y < topY) topY = y;
                            if (x < stemX) stemX = x;
                        }
                    }
                }
                if (topY < 80 && stemX >= 20 && stemX < 100) {
                    const uint32_t barH = 11;
                    const uint32_t barW = 16;
                    for (uint32_t dy = 0; dy < barH && (topY + dy) < 128; ++dy) {
                        const uint32_t y = topY + dy;
                        uint8_t sampleVal = cellImg[y * 128 + stemX + 3];
                        if (sampleVal < 180) sampleVal = 235;
                        for (uint32_t dx = 1; dx <= barW; ++dx) {
                            uint8_t v = sampleVal;
                            if (dy == 0 || dy == barH - 1 || dx == barW) v = static_cast<uint8_t>(v * 3 / 4);
                            uint8_t& dstPx = cellImgHard[y * 128 + (stemX - dx)];
                            if (v > dstPx) dstPx = v;
                        }
                    }
                }

                // Encode cell 86 ('Ъ') into mip 0
                for (uint32_t by = 0; by < 32; ++by) {
                    uint8_t* row = buf0 + static_cast<size_t>(by0 + by) * pitch0;
                    for (uint32_t bx = 0; bx < 32; ++bx) {
                        uint8_t blkPx[16];
                        for (uint32_t py = 0; py < 4; ++py) {
                            for (uint32_t pxi = 0; pxi < 4; ++pxi) {
                                blkPx[py * 4 + pxi] = cellImgHard[(by * 4 + py) * 128 + (bx * 4 + pxi)];
                            }
                        }
                        EncodeBc4Block(blkPx, row + (hard_bx0 + bx) * 8);
                    }
                }

                tmpBufs[0] = buf0;
                modInit[0].pSysMem = buf0;
            }
        }

        // Mips 1..5 (64x64 down to 4x4 per cell): 2x2 box downsample + clean BC4 encode for both 'Ь' (85) and 'Ъ' (86)
        const uint32_t mipsToPatch = (pDesc->MipLevels < 6) ? pDesc->MipLevels : 6;
        uint32_t curDim = 128;
        for (uint32_t m = 1; m < mipsToPatch; ++m) {
            const uint32_t nextDim = curDim >> 1;
            std::vector<uint8_t> nextImg(nextDim * nextDim, 0);
            std::vector<uint8_t> nextHard(nextDim * nextDim, 0);
            for (uint32_t y = 0; y < nextDim; ++y) {
                for (uint32_t x = 0; x < nextDim; ++x) {
                    uint32_t s = cellImg[(y * 2) * curDim + (x * 2)] +
                                 cellImg[(y * 2) * curDim + (x * 2 + 1)] +
                                 cellImg[(y * 2 + 1) * curDim + (x * 2)] +
                                 cellImg[(y * 2 + 1) * curDim + (x * 2 + 1)];
                    nextImg[y * nextDim + x] = static_cast<uint8_t>((s + 2) >> 2);

                    uint32_t sh = cellImgHard[(y * 2) * curDim + (x * 2)] +
                                  cellImgHard[(y * 2) * curDim + (x * 2 + 1)] +
                                  cellImgHard[(y * 2 + 1) * curDim + (x * 2)] +
                                  cellImgHard[(y * 2 + 1) * curDim + (x * 2 + 1)];
                    nextHard[y * nextDim + x] = static_cast<uint8_t>((sh + 2) >> 2);
                }
            }
            cellImg.swap(nextImg);
            cellImgHard.swap(nextHard);
            curDim = nextDim;

            if (!pInit[m].pSysMem) continue;
            const uint32_t bh = (2048u >> m) / 4u;
            const uint32_t pitch = pInit[m].SysMemPitch;
            const size_t sz = static_cast<size_t>(bh) * pitch;
            auto* buf = static_cast<uint8_t*>(malloc(sz));
            if (!buf) continue;
            memcpy(buf, pInit[m].pSysMem, sz);

            const uint32_t cb = curDim / 4u; // 16, 8, 4, 2, 1
            const uint32_t dst_bx0  = 5u * cb;
            const uint32_t hard_bx0 = 6u * cb;
            const uint32_t by0      = 10u * cb;
            for (uint32_t by = 0; by < cb; ++by) {
                uint8_t* row = buf + static_cast<size_t>(by0 + by) * pitch;
                for (uint32_t bx = 0; bx < cb; ++bx) {
                    uint8_t blkPx[16], blkHard[16];
                    for (uint32_t py = 0; py < 4; ++py) {
                        for (uint32_t pxi = 0; pxi < 4; ++pxi) {
                            blkPx[py * 4 + pxi]   = cellImg[(by * 4 + py) * curDim + (bx * 4 + pxi)];
                            blkHard[py * 4 + pxi] = cellImgHard[(by * 4 + py) * curDim + (bx * 4 + pxi)];
                        }
                    }
                    EncodeBc4Block(blkPx,   row + (dst_bx0 + bx) * 8);
                    EncodeBc4Block(blkHard, row + (hard_bx0 + bx) * 8);
                }
            }
            tmpBufs[m] = buf;
            modInit[m].pSysMem = buf;
        }

        HRESULT hr = g_OrigCreateTexture2D(pDev, pDesc, modInit, ppTex);
        for (uint32_t m = 0; m < 6; ++m) {
            if (tmpBufs[m]) free(tmpBufs[m]);
        }
        LogMsg("[textmesh] Patched 1024x2048 BC4_UNORM font atlas: injected 'Ь' (85) and 'Ъ' (86) (mips=%u, hr=0x%08X)",
               mipsToPatch, static_cast<uint32_t>(hr));
        return hr;
    }

    return g_OrigCreateTexture2D(pDev, pDesc, pInit, ppTex);
}

static void DiscoverAndLoadPluginsOnce();

static HRESULT WINAPI Hook_D3D11CreateDevice(
    void* pAdapter, uint32_t DriverType, HMODULE Software, uint32_t Flags,
    const uint32_t* pFeatureLevels, uint32_t FeatureLevels, uint32_t SDKVersion,
    void** ppDevice, uint32_t* pFeatureLevel, void** ppImmediateContext) {

    // Wait for (or trigger) plugin discovery before the first D3D11 device is created.
    if (InterlockedCompareExchange(&g_PluginsDiscovered, 0, 0) == 0) {
        DiscoverAndLoadPluginsOnce();
    }

    HRESULT hr = g_OrigD3D11CreateDevice(
        pAdapter, DriverType, Software, Flags,
        pFeatureLevels, FeatureLevels, SDKVersion,
        ppDevice, pFeatureLevel, ppImmediateContext);

    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        PatchTextMeshTablesOnce();
        void** vtbl = *reinterpret_cast<void***>(*ppDevice);
        if (vtbl && vtbl != g_HookedDeviceVtbl && vtbl[5] != reinterpret_cast<void*>(&Hook_CreateTexture2D)) {
            DWORD oldProt = 0;
            if (VirtualProtect(&vtbl[5], sizeof(void*), PAGE_READWRITE, &oldProt)) {
                g_OrigCreateTexture2D = reinterpret_cast<CreateTexture2DFn>(vtbl[5]);
                vtbl[5] = reinterpret_cast<void*>(&Hook_CreateTexture2D);
                g_HookedDeviceVtbl = vtbl;
                VirtualProtect(&vtbl[5], sizeof(void*), oldProt, &oldProt);
                LogMsg("[textmesh] Hooked ID3D11Device::CreateTexture2D via vtbl %p", vtbl);
            }
        }
    }
    return hr;
}

static bool HookExeIatEntry(HMODULE mod, const char* dllName, const char* fnName,
                            void* hookFn, void** outOrig) {
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos  = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return false;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* curDll = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(curDll, dllName) != 0) continue;

        auto* ilt = reinterpret_cast<IMAGE_THUNK_DATA64*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + imp->FirstThunk);
        for (; ilt->u1.AddressOfData; ++ilt, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL64(ilt->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + ilt->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(ibn->Name), fnName) == 0) {
                DWORD oldProt = 0;
                if (VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                    *outOrig = reinterpret_cast<void*>(iat->u1.Function);
                    iat->u1.Function = reinterpret_cast<ULONGLONG>(hookFn);
                    VirtualProtect(&iat->u1.Function, sizeof(void*), oldProt, &oldProt);
                    return true;
                }
            }
        }
    }
    return false;
}

// ============================================================================
// Hook 2: OverlayResourceDomain::Find (0x1406F43A0 in 4.4.2.1)
// Intercepts FGDK:Text:txt lookups and DefaultExtendedCharacterSet:kerning
// ============================================================================
using FindResourceFn = ResourceEntry*(__fastcall*)(void* domain, CobraString** namePtr, uint32_t hash);
static Detour15       g_LocDetour;
static FindResourceFn g_OrigFind = nullptr;

static ResourceEntry* __fastcall Hook_OverlayResourceDomainFind(
    void* domain, CobraString** namePtr, uint32_t hash) {

    ResourceEntry* entry = g_OrigFind(domain, namePtr, hash);
    if (!entry || !namePtr) return entry;

    CobraString* s = *namePtr;
    if (!s || s->len <= 4 || s->len > 512) return entry;

    const size_t n = static_cast<size_t>(s->len);
    const char*  c = s->chars;

    // Intercept fonts_cyrillic:gfx (or fonts_roman:gfx) once at startup to inject ed_custom_fonts.gfx
    static volatile LONG s_SwappedGfx = 0;
    if (g_CustomFontsActive && !s_SwappedGfx &&
        ((n == 18 && _strnicmp(c, "fonts_cyrillic:gfx", 18) == 0) ||
         (n == 15 && _strnicmp(c, "fonts_roman:gfx", 15) == 0))) {
        uint64_t rawPtr = entry->data_ptr;
        if (rawPtr != 0 && (rawPtr & 3ULL) == 0) {
            if (InterlockedCompareExchange(&s_SwappedGfx, 1, 0) == 0) {
                auto* base = reinterpret_cast<uint8_t*>(rawPtr);
                // Scan first 64 bytes of FGDK:GFx4:gfx header for pointer to "CFX\x1b" + matching size
                bool patched = false;
                for (size_t off = 0; off <= 48; off += 8) {
                    uint8_t* ptrCandidate = *reinterpret_cast<uint8_t**>(base + off);
                    if (reinterpret_cast<uintptr_t>(ptrCandidate) > 0x10000ULL &&
                        !IsBadReadPtr(ptrCandidate, 8) &&
                        memcmp(ptrCandidate, "CFX\x1b", 4) == 0) {
                        // Locate matching uint32 size field adjacent to ptr (off + 8)
                        const size_t sOff = off + 8;
                        uint32_t v = *reinterpret_cast<uint32_t*>(base + sOff);
                        if (v >= 100000 && v <= 500000) {
                            // Copy IN-PLACE into Cobra's own buffer (do NOT replace ptr@+0x0,
                            // because Cobra's GFxFile destructor calls Cobra::Free(ptr@+0x0) after parsing!).
                            if (g_CustomFontGfxBytes.size() <= v) {
                                memcpy(ptrCandidate, g_CustomFontGfxBytes.data(), g_CustomFontGfxBytes.size());
                                *reinterpret_cast<uint32_t*>(base + sOff) = static_cast<uint32_t>(g_CustomFontGfxBytes.size());
                                LogMsg("[font] Replaced '%.*s' CFX in-place (ptr@+0x%zx=%p, size@+0x%zx: %u -> %zu bytes)",
                                       static_cast<int>(n), c, off, ptrCandidate, sOff, v, g_CustomFontGfxBytes.size());
                                patched = true;
                            } else {
                                LogMsg("[font] Error: ed_custom_fonts.gfx (%zu bytes) exceeds '%.*s' buffer (%u bytes)!",
                                       g_CustomFontGfxBytes.size(), static_cast<int>(n), c, v);
                            }
                            break;
                        }
                    }
                }
                if (!patched) {
                    LogMsg("[font] Warning: could not locate CFX pointer inside '%.*s' header @ %p",
                           static_cast<int>(n), c, base);
                }
            }
        }
        return entry;
    }

    // Intercept DefaultExtendedCharacterSet:kerning once at startup
    static volatile LONG s_KerningDone = 0;
    if (!s_KerningDone && n == 35 && memcmp(c, "DefaultExtendedCharacterSet:kerning", 35) == 0) {
        PatchKerningResourceIfNeeded(entry);
        InterlockedExchange(&s_KerningDone, 1);
        return entry;
    }

    // Fast-path: only touch resources ending with ":txt" (case-insensitive)
    if (c[n - 4] != ':' ||
        (c[n - 3] | 0x20) != 't' ||
        (c[n - 2] | 0x20) != 'x' ||
        (c[n - 1] | 0x20) != 't') {
        return entry;
    }

    // Only patch loaded entries (low 2 tag bits == 0, non-null)
    uint64_t rawPtr = entry->data_ptr;
    if (rawPtr == 0 || (rawPtr & 3ULL) != 0) return entry;

    // Lowercase key before ":txt" on stack
    const size_t keyLen = n - 4;
    char keyBuf[512];
    for (size_t i = 0; i < keyLen; ++i) {
        char ch = c[i];
        keyBuf[i] = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + 0x20) : ch;
    }

    const bool enMode     = (g_CfgUiLangEn != 0);
    const bool isRuClient = (g_ClientIsRussian != 0);
    const bool needEnPack = (enMode && isRuClient);
    const bool needRuPack = (!enMode && !isRuClient);
    if (needEnPack && !g_EnPackLoaded) EnsureEnPackLoaded();
    if (needRuPack && !g_RuPackLoaded) EnsureRuPackLoaded();

    const bool locActive = IsLocActive();
    AcquireSRWLockShared(&g_PatchDataLock);
    PatchedText* pt = nullptr;
    if (needEnPack) {
        auto it = g_EnPatches.find(std::string_view(keyBuf, keyLen));
        if (it != g_EnPatches.end()) pt = it->second;
    } else if (needRuPack) {
        if (locActive) {
            auto it = g_LocPatches.find(std::string_view(keyBuf, keyLen));
            if (it != g_LocPatches.end()) pt = it->second;
        }
        if (!pt) {
            auto it = g_RuPatches.find(std::string_view(keyBuf, keyLen));
            if (it != g_RuPatches.end()) pt = it->second;
        }
    } else if (!enMode && locActive) {
        auto it = g_LocPatches.find(std::string_view(keyBuf, keyLen));
        if (it != g_LocPatches.end()) pt = it->second;
    }
    ReleaseSRWLockShared(&g_PatchDataLock);

    // Track every resolved :txt entry so live RU <-> EN switching works without restart.
    // Fast-path uses a shared (reader) lock so multi-threaded Cobra lookups run lock-free in parallel;
    // exclusive lock is only acquired once per brand-new ResourceEntry*.
    bool alreadyTracked = false;
    AcquireSRWLockShared(&g_TrackedLock);
    alreadyTracked = (g_TrackedEntries.find(entry) != g_TrackedEntries.end());
    ReleaseSRWLockShared(&g_TrackedLock);
    if (!alreadyTracked) {
        AcquireSRWLockExclusive(&g_TrackedLock);
        if (g_TrackedEntries.find(entry) == g_TrackedEntries.end()) {
            g_TrackedEntries.emplace(entry, TrackedLocEntry{ rawPtr, std::string(keyBuf, keyLen) });
        }
        ReleaseSRWLockExclusive(&g_TrackedLock);
    }

    if (pt) {
        uint64_t newPtr = reinterpret_cast<uint64_t>(pt);
        if (rawPtr != newPtr) {
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&entry->data_ptr),
                                  static_cast<LONG64>(newPtr));
        }
    }
    return entry;
}

// ============================================================================
// Hook 3: GFx::FontManager::CreateFontHandle (0x1402ABCF0 in 4.4.2.1)
// Forces UI text font requests (including embedded/unmapped SWF fonts like
// Sintony Bold / local Euro Caps) to resolve to Hypatia Sans Pro from FontLib,
// fixing Russian UI squares (#01..#33) and the Euro Caps Ь->Й glyph bug (#04/#05).
// ============================================================================
using CreateFontHandleFn = void*(__fastcall*)(
    void* self, const char* fontName, uint32_t matchFontFlags,
    uint64_t a4, uint64_t a5, uint64_t a6);
static Detour15           g_CreateFontDetour;
static CreateFontHandleFn g_OrigCreateFontHandle = nullptr;
static SRWLOCK            g_SeenFontsLock = SRWLOCK_INIT;
static std::unordered_set<std::string> g_SeenFonts;

static bool IsIconOrSymbolFont(const char* name) {
    if (!name || !name[0]) return true;
    char lower[128];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(lower); ++i) {
        char c = name[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 0x20) : c;
    }
    lower[i] = '\0';
    return strstr(lower, "icon") != nullptr ||
           strstr(lower, "symbol") != nullptr ||
           strstr(lower, "glyph") != nullptr ||
           strstr(lower, "wingding") != nullptr ||
           strstr(lower, "webding") != nullptr ||
           strstr(lower, "dingbat") != nullptr ||
           strstr(lower, "button") != nullptr;
}

static void* __fastcall Hook_CreateFontHandle(
    void* self, const char* fontName, uint32_t matchFontFlags,
    uint64_t a4, uint64_t a5, uint64_t a6) {

    const char* effectiveName = fontName;
    bool redirected = false;

    if (g_FontFixActive && fontName && fontName[0] && !IsIconOrSymbolFont(fontName)) {
        if (g_CustomFontsActive) {
            // Preserve EN-style font hierarchy (Euro Caps / Telegrama Render / Sintony / Sintony Bold)
            if (_stricmp(fontName, "Arial") == 0 || _stricmp(fontName, "Times New Roman") == 0) {
                effectiveName = "Sintony";
                redirected = true;
            }
        } else if (_stricmp(fontName, "Hypatia Sans Pro") != 0) {
            effectiveName = "Hypatia Sans Pro";
            redirected = true;
        }
    }

    void* res = g_OrigCreateFontHandle(self, effectiveName, matchFontFlags, a4, a5, a6);

    if (fontName && fontName[0]) {
        bool isNew = false;
        AcquireSRWLockExclusive(&g_SeenFontsLock);
        isNew = g_SeenFonts.emplace(fontName).second;
        ReleaseSRWLockExclusive(&g_SeenFontsLock);
        if (isNew) {
            const char* actualName = "(null)";
            if (res) {
                void* fontObj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(res) + 0x30);
                if (fontObj) {
                    using GetNameFn = const char*(__fastcall*)(void*);
                    auto vtbl = *reinterpret_cast<void***>(fontObj);
                    if (vtbl && vtbl[1]) {
                        const char* n = reinterpret_cast<GetNameFn>(vtbl[1])(fontObj);
                        if (n) actualName = n;
                    }
                }
            }
            LogMsg("[fontmgr] CreateFontHandle('%s', flags=0x%X) -> req='%s', got='%s'",
                   fontName, matchFontFlags,
                   redirected ? effectiveName : "(orig)", actualName);
        }
    }

    return res;
}

// ============================================================================
// Hook 3b: GFx::LoadProcess::AddFontDataResource (0x140246E80 in 4.4.2.1)
// Captures Hypatia Sans Pro Render::Font* from fonts_cyrillic.gfx and swaps
// any embedded DefineFont2/3 Euro Caps (or other text fonts) in individual
// .gfx movies (such as 3D concourse terminal standby screens) to Hypatia Sans Pro.
// ============================================================================
using AddFontDataResourceFn = void*(__fastcall*)(
    void* loadProc, void* outHandle, uint32_t* fontId, void* pFont);
static Detour15              g_AddFontDataDetour;
static AddFontDataResourceFn g_OrigAddFontData = nullptr;
static void* volatile        g_HypatiaFontObj     = nullptr;
static void* volatile        g_CustomEuroCaps     = nullptr;
static void* volatile        g_CustomSintony      = nullptr;
static void* volatile        g_CustomSintonyBold  = nullptr;
static void* volatile        g_CustomTelegrama    = nullptr;

static void* __fastcall Hook_AddFontDataResource(
    void* loadProc, void* outHandle, uint32_t* fontId, void* pFont) {

    if (!g_FontFixActive) {
        return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
    }

    const char* name = nullptr;
    if (pFont) {
        using GetNameFn = const char*(__fastcall*)(void*);
        auto vtbl = *reinterpret_cast<void***>(pFont);
        if (vtbl && vtbl[1]) {
            name = reinterpret_cast<GetNameFn>(vtbl[1])(pFont);
        }
    }

    if (name && name[0]) {
        auto addRef = [](void* f) {
            InterlockedIncrement(reinterpret_cast<volatile LONG*>(reinterpret_cast<uint8_t*>(f) + 8));
        };

        if (g_CustomFontsActive) {
            // Capture our 4 custom Cyrillic fonts on first load (from ed_custom_fonts.gfx),
            // then swap any subsequent broken embedded fonts in individual .gfx movies.
            if (_stricmp(name, "Telegrama Render") == 0 && !g_CustomTelegrama) {
                addRef(pFont); g_CustomTelegrama = pFont;
                LogMsg("[fontdata] Captured custom Telegrama Render = %p", pFont);
                return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
            }
            if (_stricmp(name, "Euro Caps") == 0 && !g_CustomEuroCaps) {
                addRef(pFont); g_CustomEuroCaps = pFont;
                LogMsg("[fontdata] Captured custom Euro Caps = %p", pFont);
                return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
            }
            if (_stricmp(name, "Sintony Bold") == 0 && !g_CustomSintonyBold) {
                addRef(pFont); g_CustomSintonyBold = pFont;
                LogMsg("[fontdata] Captured custom Sintony Bold = %p", pFont);
                return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
            }
            if (_stricmp(name, "Sintony") == 0 && !g_CustomSintony) {
                addRef(pFont); g_CustomSintony = pFont;
                LogMsg("[fontdata] Captured custom Sintony = %p", pFont);
                return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
            }
            if (_stricmp(name, "Hypatia Sans Pro") == 0 && !g_HypatiaFontObj) {
                addRef(pFont); g_HypatiaFontObj = pFont;
                LogMsg("[fontdata] Captured custom Hypatia Sans Pro = %p", pFont);
                return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
            }

            void* effectiveFont = pFont;
            if (!IsIconOrSymbolFont(name)) {
                if (_stricmp(name, "Telegrama Render") == 0 && g_CustomTelegrama) effectiveFont = g_CustomTelegrama;
                else if (_stricmp(name, "Euro Caps") == 0 && g_CustomEuroCaps) effectiveFont = g_CustomEuroCaps;
                else if (_stricmp(name, "Sintony Bold") == 0 && g_CustomSintonyBold) effectiveFont = g_CustomSintonyBold;
                else if (g_CustomSintony) effectiveFont = g_CustomSintony;
            }
            return g_OrigAddFontData(loadProc, outHandle, fontId, effectiveFont);
        }

        if (_stricmp(name, "Hypatia Sans Pro") == 0 && !g_HypatiaFontObj) {
            addRef(pFont);
            g_HypatiaFontObj = pFont;
            LogMsg("[fontdata] Captured Hypatia Sans Pro Render::Font* = %p", pFont);
        }

        bool swapped = false;
        void* effectiveFont = pFont;
        if (g_HypatiaFontObj &&
            _stricmp(name, "Hypatia Sans Pro") != 0 &&
            !IsIconOrSymbolFont(name)) {
            effectiveFont = g_HypatiaFontObj;
            swapped = true;
        }

        std::string key = std::string("fd:") + name + (swapped ? ":swap" : ":orig");
        bool isNew = false;
        AcquireSRWLockExclusive(&g_SeenFontsLock);
        isNew = g_SeenFonts.emplace(key).second;
        ReleaseSRWLockExclusive(&g_SeenFontsLock);
        if (isNew) {
            LogMsg("[fontdata] AddFontDataResource('%s', id=%u) -> %s",
                   name, fontId ? *fontId : 0u,
                   swapped ? "SWAPPED to Hypatia Sans Pro" : "kept");
        }

        return g_OrigAddFontData(loadProc, outHandle, fontId, effectiveFont);
    }

    LogMsg("[fontdata] AddFontDataResource('<empty>', id=%u, pFont=%p)",
           fontId ? *fontId : 0u, pFont);
    return g_OrigAddFontData(loadProc, outHandle, fontId, pFont);
}

// ============================================================================
// Hook 4: Scaleform AS3 TextField::textSet & htmlTextSet
// Exact-match replacement for raw/server strings like "Mysterious Stranger"
// ============================================================================
using TextFieldSetterFn = void(__fastcall*)(
    void* a1, void* a2, void* a3, void* a4, uint64_t a5, AS3Value* val);
static DetourN           g_TextSetDetour;
static DetourN           g_HtmlTextSetDetour;
static TextFieldSetterFn g_OrigTextSet = nullptr;
static TextFieldSetterFn g_OrigHtmlTextSet = nullptr;

static void CallTextSetterWithPatch(
    TextFieldSetterFn origFn,
    void* a1, void* a2, void* a3, void* a4, uint64_t a5, AS3Value* val) {

    if (IsRawActive() && val && (val->Flags & 0x1F) == 0x0C && val->VStr &&
        val->VStr->pData && val->VStr->Size > 0 && val->VStr->Size < 512) {
        std::string matched;
        bool found = false;
        AcquireSRWLockShared(&g_PatchDataLock);
        auto it = g_RawPatches.find(std::string_view(val->VStr->pData, val->VStr->Size));
        if (it != g_RawPatches.end()) {
            matched = it->second;
            found = true;
        }
        ReleaseSRWLockShared(&g_PatchDataLock);

        if (found) {
            ASStringNode fakeNode{};
            fakeNode.pData     = matched.c_str();
            fakeNode.pManager  = val->VStr->pManager;
            fakeNode.pLower    = nullptr;
            fakeNode.RefCount  = 0x40000000; // never freed by Scaleform
            fakeNode.HashFlags = 0;
            fakeNode.Size      = static_cast<uint32_t>(matched.size());

            AS3Value fakeVal = *val;
            fakeVal.VStr     = &fakeNode;
            origFn(a1, a2, a3, a4, a5, &fakeVal);
            return;
        } else if (g_CfgDebugDump) {
            DumpUnpatchedRawString("textfield", std::string_view(val->VStr->pData, val->VStr->Size));
        }
    }
    origFn(a1, a2, a3, a4, a5, val);
}

static void __fastcall Hook_TextSet(
    void* a1, void* a2, void* a3, void* a4, uint64_t a5, AS3Value* val) {
    CallTextSetterWithPatch(g_OrigTextSet, a1, a2, a3, a4, a5, val);
}

static void __fastcall Hook_HtmlTextSet(
    void* a1, void* a2, void* a3, void* a4, uint64_t a5, AS3Value* val) {
    CallTextSetterWithPatch(g_OrigHtmlTextSet, a1, a2, a3, a4, a5, val);
}

static void FindTextFieldSettersInRdata(HMODULE mod, uint8_t*& outTextSet, uint8_t*& outHtmlSet) {
    outTextSet = nullptr;
    outHtmlSet = nullptr;
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos  = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;

    uint8_t* rStart = nullptr;
    size_t   rSize  = 0;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (memcmp(sec->Name, ".rdata", 6) == 0) {
            rStart = base + sec->VirtualAddress;
            rSize  = sec->Misc.VirtualSize;
            break;
        }
    }
    if (!rStart || rSize < 0x100) return;

    // Locate "htmlText\0" string in .rdata
    const char kHtml[] = "htmlText";
    uint64_t htmlStrVa = 0;
    for (size_t i = 0; i + sizeof(kHtml) <= rSize; ++i) {
        if (memcmp(rStart + i, kHtml, sizeof(kHtml)) == 0 && (i == 0 || rStart[i - 1] == 0)) {
            htmlStrVa = reinterpret_cast<uint64_t>(rStart + i);
            break;
        }
    }
    if (!htmlStrVa) return;

    // Find the 0x30-byte AS3 TextField thunk table entry referencing htmlStrVa at +0x10
    for (size_t i = 0x10; i + 0x900 <= rSize; i += 8) {
        if (*reinterpret_cast<uint64_t*>(rStart + i) == htmlStrVa) {
            uint8_t* entry0 = rStart + i - 0x10;
            uint64_t flags0 = *reinterpret_cast<uint64_t*>(entry0 + 0x20);
            uint64_t flags1 = *reinterpret_cast<uint64_t*>(entry0 + 0x30 + 0x20);
            if (flags0 == 0x10 && flags1 == 0x260) {
                outHtmlSet = *reinterpret_cast<uint8_t**>(entry0 + 0x30);
                // Scan forward in the same 0x30-byte table for "text" setter (flags == 0x260)
                for (int k = 2; k < 40; ++k) {
                    uint8_t* e = entry0 + k * 0x30;
                    uint64_t f = *reinterpret_cast<uint64_t*>(e + 0x20);
                    uint64_t nva = *reinterpret_cast<uint64_t*>(e + 0x10);
                    if (f == 0x260 && nva >= reinterpret_cast<uint64_t>(rStart) &&
                        nva + 5 <= reinterpret_cast<uint64_t>(rStart + rSize)) {
                        if (memcmp(reinterpret_cast<const char*>(nva), "text", 5) == 0) {
                            outTextSet = *reinterpret_cast<uint8_t**>(e);
                            break;
                        }
                    }
                }
                return;
            }
        }
    }
}

// ============================================================================
// Hook 6: ComputeUiFovOffsetMatrix (0x1445e74d0 in 4.4.2.1)
// Stock engine translates 3D UI panels along Z using center distance d (1.10):
//   dz = d * (tan(baseFov/2) / tan(actualFov/2) - 1)
// Curved UI panels (Outfitting, Notifications, HUD) bend toward the camera at
// their edges (z_edge = d - deltaZ, deltaZ ~ 0.15). At high FOV (75 / 110 deg)
// using d instead of (d - deltaZ) pulls the curved edges too close, clipping
// them off-screen.
// Using d_eff = d - deltaZ makes the curved edges mathematically FOV-invariant:
//   z_edge' = (d - deltaZ) * tan(baseFov/2) / tan(actualFov/2)
// Works cleanly at ANY FOV (75 deg, 90 deg, 110 deg, 120 deg) without shrinking
// panels into the center of the screen, and keeps world FOV untouched!
// ============================================================================
using UiFovOffsetMatrixFn  = float*(__fastcall*)(float* outMat, const float* baseFovRad, const float* actualFovRad, const float* dist);
using UiPanelInitSurfaceFn = void*(__fastcall*)(uint8_t* subObj, const char* panelName, const char* texName);
using UiPanelPostInitFn    = void(__fastcall*)(uint8_t* panelObj);

static Detour15             g_FovDetour;
static Detour15             g_UiPanelInitDetour;
static Detour15             g_UiPanelPostInitDetour;
static UiFovOffsetMatrixFn  g_OrigUiFovOffset     = nullptr;
static UiPanelInitSurfaceFn g_OrigUiPanelInit     = nullptr;
static UiPanelPostInitFn    g_OrigUiPanelPostInit = nullptr;

static SRWLOCK                         g_FlatPanelsLock = SRWLOCK_INIT;
static std::unordered_set<void*>       g_FlatUiPanels;
static std::unordered_set<std::string> g_SeenPanelNames;

static bool ContainsIgnoreCase(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return false;
    const size_t nLen = strlen(needle);
    for (const char* p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nLen && p[i]) {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 0x20);
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 0x20);
            if (a != b) break;
            ++i;
        }
        if (i == nLen) return true;
    }
    return false;
}

static void* __fastcall Hook_UiPanelInitSurface(uint8_t* subObj, const char* panelName, const char* texName) {
    void* res = g_OrigUiPanelInit(subObj, panelName, texName);
    if (subObj) {
        void* panelObj = subObj - 0x50;
        const bool isFlat =
            ContainsIgnoreCase(panelName, "MainMenu") ||
            ContainsIgnoreCase(texName, "MainMenu") ||
            ContainsIgnoreCase(panelName, "FrontEnd") ||
            ContainsIgnoreCase(texName, "FrontEnd") ||
            ContainsIgnoreCase(panelName, "MapUI");

        bool isNewName = false;
        std::string logKey = std::string(panelName ? panelName : "") + "|" + std::string(texName ? texName : "");
        AcquireSRWLockExclusive(&g_FlatPanelsLock);
        if (isFlat) {
            g_FlatUiPanels.insert(panelObj);
        } else {
            g_FlatUiPanels.erase(panelObj);
        }
        if (g_SeenPanelNames.size() < 64) {
            isNewName = g_SeenPanelNames.emplace(logKey).second;
        }
        ReleaseSRWLockExclusive(&g_FlatPanelsLock);

        if (isNewName) {
            LogMsg("[ui-panel] name='%s', tex='%s' -> %s",
                   panelName ? panelName : "(null)",
                   texName ? texName : "(null)",
                   isFlat ? "FLAT (skip FOV fix)" : "CURVED");
        }
    }
    return res;
}

static void __fastcall Hook_UiPanelPostInit(uint8_t* panelObj) {
    g_OrigUiPanelPostInit(panelObj);
    if (panelObj) {
        bool isFlat = false;
        AcquireSRWLockExclusive(&g_FlatPanelsLock);
        isFlat = (g_FlatUiPanels.erase(panelObj) > 0);
        ReleaseSRWLockExclusive(&g_FlatPanelsLock);

        // Tag the low 4 mantissa bits of dist ([panelObj + 0x730]) with 0xA for flat panels,
        // 0x0 for curved panels (< 1e-6 m precision impact, zero per-frame lock overhead).
        auto* distPtr = reinterpret_cast<float*>(panelObj + 0x730);
        if (*distPtr > 0.2f && *distPtr < 10.0f) {
            uint32_t bits = 0;
            memcpy(&bits, distPtr, 4);
            bits = (bits & ~0xFu) | (isFlat ? 0xAu : 0x0u);
            memcpy(distPtr, &bits, 4);
        }
    }
}

static float* __fastcall Hook_UiFovOffsetMatrix(float* outMat, const float* baseFovRad, const float* actualFovRad, const float* dist) {
    float* res = g_OrigUiFovOffset(outMat, baseFovRad, actualFovRad, dist);
    if (g_CfgClampFov && res && baseFovRad && actualFovRad && dist) {
        uint32_t distBits = 0;
        memcpy(&distBits, dist, 4);
        if ((distBits & 0xFu) == 0xAu) {
            return res; // Flat panel (MainMenu / FrontEnd) -> 0% shift
        }
        if (*actualFovRad > *baseFovRad + 0.01f && *dist > g_UiCurveDeltaZ + 0.1f) {
            const float d      = *dist;
            const float dzOrig = res[14];       // d * (r - 1), negative when actualFov > baseFov
            const float zOrig  = d + dzOrig;    // d * r
            if (dzOrig < 0.0f && zOrig > 0.05f) {
                // Curved-edge shift: delta = g_UiCurveDeltaZ * (1 - r) = -dzOrig * (g_UiCurveDeltaZ / d)
                // Cap relative depth pullback to 10% so ultra-high on-foot FOV (110 deg) keeps
                // notifications tucked cleanly in the bottom-right corner instead of floating up.
                float delta    = (-dzOrig) * (g_UiCurveDeltaZ / d);
                float maxDelta = zOrig * 0.10f;
                if (delta > maxDelta) delta = maxDelta;
                res[14] = dzOrig + delta;
            }
        }
    }
    return res;
}

// ============================================================================
// Hook 7: LookupEngineerField (0x140e799a0 in 4.4.2.1)
// Frontier's server sends Bill Turner's Homeworld translated as "Алиот" instead
// of "Alioth", which breaks Galaxy Map lookup & distance calculation.
// Fixing it in-place on "Homeworld" lookup restores both distance and map link!
// ============================================================================
using LookupEngineerFieldFn = uint8_t*(__fastcall*)(void* map, const char* key);
static Detour15              g_EngFieldDetour;
static LookupEngineerFieldFn g_OrigLookupEngField = nullptr;

static uint8_t* __fastcall Hook_LookupEngineerField(void* map, const char* key) {
    uint8_t* entry = g_OrigLookupEngField(map, key);
    if (entry && key && key[0] == 'H' && strcmp(key, "Homeworld") == 0) {
        auto* s = *reinterpret_cast<CobraString**>(entry + 0x10);
        if (s && s->len >= 6 && s->len <= 32) {
            static const struct { const char* ru; size_t ruLen; const char* en; size_t enLen; } kSysFixes[] = {
                { "\xD0\x90\xD0\xBB\xD0\xB8\xD0\xBE\xD1\x82", 10, "Alioth",  6 }, // Алиот
                { "\xD0\xA1\xD0\xB8\xD1\x80\xD0\xB8\xD1\x83\xD1\x81", 12, "Sirius",  6 }, // Сириус
                { "\xD0\x90\xD1\x85\xD0\xB5\xD0\xBD\xD0\xB0\xD1\x80", 12, "Achenar", 7 }, // Ахенар
                { "\xD0\xA1\xD0\xBE\xD0\xBB\xD0\xBD\xD1\x86\xD0\xB5", 12, "Sol",     3 }, // Солнце
                { "\xD0\xA1\xD0\xBE\xD0\xBB",                         6,  "Sol",     3 }, // Сол
                { "\xD0\x9A\xD0\xBE\xD0\xBB\xD0\xBE\xD0\xBD\xD0\xB8\xD1\x8F", 14, "Colonia", 7 }, // Колония
                { "\xD0\x92\xD0\xB5\xD0\xB3\xD0\xB0",                         8,  "Vega",    4 }, // Вега
                { "\xD0\x9F\xD1\x80\xD0\xBE\xD1\x86\xD0\xB8\xD0\xBE\xD0\xBD", 14, "Procyon", 7 }, // Процион
                { "\xD0\x90\xD0\xBB\xD1\x8C\xD1\x82\xD0\xB0\xD0\xB8\xD1\x80", 14, "Altair",  6 }, // Альтаир
            };
            bool fixed = false;
            for (const auto& f : kSysFixes) {
                if (s->len == f.ruLen && memcmp(s->chars, f.ru, f.ruLen) == 0) {
                    memcpy(s->chars, f.en, f.enLen + 1);
                    s->len = f.enLen;
                    LogMsg("[engineer] Fixed Homeworld: '%s' -> '%s'", f.ru, f.en);
                    fixed = true;
                    break;
                }
            }
            if (!fixed && static_cast<unsigned char>(s->chars[0]) >= 0x80) {
                LogMsg("[engineer] Unmapped non-ASCII Homeworld: '%.*s'", static_cast<int>(s->len), s->chars);
            }
        }
    }
    return entry;
}

// ============================================================================
// Hook 8: GetKeyNamesForLayout (0x1405cae20 in 4.4.2.1)
// Returns the cached 159-entry table of display key labels for a Windows
// keyboard layout ID (called exclusively by GetKeyDisplayName 0x1405cb6c0).
// Forcing layoutId = 0x0409 (EN-US QWERTY) keeps HUD/menu action prompts in
// English regardless of active keyboard layout, without affecting chat input.
// ============================================================================
using GetKeyNamesForLayoutFn = void*(__fastcall*)(void* kbDev, uint32_t layoutId);
static DetourN                g_KeyNamesDetour;
static GetKeyNamesForLayoutFn g_OrigGetKeyNamesForLayout = nullptr;

static void* __fastcall Hook_GetKeyNamesForLayout(void* kbDev, uint32_t layoutId) {
    if (g_CfgEnKeyHints) {
        layoutId = 0x00000409u; // EN-US QWERTY
    }
    return g_OrigGetKeyNamesForLayout(kbDev, layoutId);
}

// ============================================================================
// Hook 9: GFx::Text::StyledText::ParseHtml (wchar_t*, 0x14033e130 in 4.4.2.1 /
// 0x14033f750 in 4.5.0.0)
// Single convergence point for both UTF-8 and UTF-16 ParseHtml paths (including
// DefineEditText initial HTML processed through GFx::Translator, such as "RIGS"
// in humanoid_hud and "Success ChANCE:" in cockpitexternalpanel).
// ============================================================================
using ParseHtmlWFn = bool(__fastcall*)(
    void* styledText, const wchar_t* pstr, size_t length, uint64_t a4,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9);
static DetourN      g_ParseHtmlDetour;
static ParseHtmlWFn g_OrigParseHtmlW = nullptr;

static bool __fastcall Hook_ParseHtmlW(
    void* styledText, const wchar_t* pstr, size_t length, uint64_t a4,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9) {

    if (IsRawActive() && pstr && length > 0 && length < 512) {
        const std::wstring_view html(pstr, length);
        size_t spanStart = 0, spanLen = 0;
        if (edloc::ExtractSingleHtmlTextSpanW(html, spanStart, spanLen)) {
            char utf8Buf[512];
            const int utf8Len = WideCharToMultiByte(
                CP_UTF8, 0, pstr + spanStart, static_cast<int>(spanLen),
                utf8Buf, static_cast<int>(sizeof(utf8Buf)), nullptr, nullptr);
            if (utf8Len > 0) {
                std::string matched;
                bool found = false;
                AcquireSRWLockShared(&g_PatchDataLock);
                auto it = g_RawPatches.find(std::string_view(utf8Buf, static_cast<size_t>(utf8Len)));
                if (it != g_RawPatches.end()) {
                    matched = it->second;
                    found = true;
                }
                ReleaseSRWLockShared(&g_PatchDataLock);

                if (found) {
                    const int replWLen = MultiByteToWideChar(
                        CP_UTF8, 0, matched.data(), static_cast<int>(matched.size()), nullptr, 0);
                    if (replWLen > 0) {
                        std::wstring rebuilt;
                        rebuilt.resize(length - spanLen + static_cast<size_t>(replWLen));
                        memcpy(rebuilt.data(), pstr, spanStart * sizeof(wchar_t));
                        MultiByteToWideChar(
                            CP_UTF8, 0, matched.data(), static_cast<int>(matched.size()),
                            rebuilt.data() + spanStart, replWLen);
                        const size_t tailOff = spanStart + spanLen;
                        memcpy(rebuilt.data() + spanStart + static_cast<size_t>(replWLen),
                               pstr + tailOff, (length - tailOff) * sizeof(wchar_t));
                        return g_OrigParseHtmlW(
                            styledText, rebuilt.c_str(), rebuilt.size(), a4, a5, a6, a7, a8, a9);
                    }
                } else if (g_CfgDebugDump) {
                    DumpUnpatchedRawString("html", std::string_view(utf8Buf, static_cast<size_t>(utf8Len)));
                }
            }
        }
    }
    return g_OrigParseHtmlW(styledText, pstr, length, a4, a5, a6, a7, a8, a9);
}

// ============================================================================
// Draggable Top-Left Elite-themed Win32 Overlay (F6 toggle, live switches,
// auto-RU client detection, hot-reload JSON, saved in ed_loc_config.ini)
// ============================================================================
static void ReloadAllPatches() {
    RefreshAvailableFiles();
    AcquireSRWLockExclusive(&g_PatchDataLock);
    g_RawPatches.clear();
    LoadRawPatchJson();
    LoadLocJsonFile(L"ed_loc_patch.json");
    ReleaseSRWLockExclusive(&g_PatchDataLock);
    ApplyLocActiveState();
    RefreshOverlayUi();
    LogMsg("[overlay] Hot-reloaded JSON patches (txt=%zu, raw=%zu)",
           g_LocPatches.size(), g_RawPatches.size());
}

static void PluginHost_LogLine(const char* msg) {
    if (msg) LogMsg("%s", msg);
}

static bool PluginHost_IsOverlayRussian() {
    return IsOverlayRussian();
}

static bool PluginHost_IsOverlayOpen() {
    return g_OverlayVisible != 0;
}

static const char* PluginHost_GetGameVersion() {
    return ED_FIX_GAME_VER;
}

static SRWLOCK                                g_AobCacheLock = SRWLOCK_INIT;
static TextSection                            g_CachedTextSec{};
static bool                                   g_CachedTextInit = false;
static std::unordered_map<std::string, uint8_t*> g_AobCache;

static uint8_t* PluginHost_FindPattern(const int16_t* pat, size_t patLen) {
    if (!pat || patLen < 3) return nullptr;
    std::string key(reinterpret_cast<const char*>(pat), patLen * sizeof(int16_t));

    AcquireSRWLockShared(&g_AobCacheLock);
    if (g_CachedTextInit) {
        auto it = g_AobCache.find(key);
        if (it != g_AobCache.end()) {
            uint8_t* res = it->second;
            ReleaseSRWLockShared(&g_AobCacheLock);
            return res;
        }
    }
    ReleaseSRWLockShared(&g_AobCacheLock);

    AcquireSRWLockExclusive(&g_AobCacheLock);
    if (!g_CachedTextInit) {
        g_CachedTextSec = GetTextSection(GetModuleHandleW(nullptr));
        g_CachedTextInit = true;
    }
    auto it = g_AobCache.find(key);
    if (it != g_AobCache.end()) {
        uint8_t* res = it->second;
        ReleaseSRWLockExclusive(&g_AobCacheLock);
        return res;
    }
    uint8_t* found = FindPattern(g_CachedTextSec, pat, patLen);
    g_AobCache.emplace(std::move(key), found);
    ReleaseSRWLockExclusive(&g_AobCacheLock);
    return found;
}

static bool PluginHost_GetGameTextSection(uint8_t** outStart, size_t* outSize) {
    if (!outStart || !outSize) return false;
    AcquireSRWLockShared(&g_AobCacheLock);
    if (g_CachedTextInit) {
        *outStart = g_CachedTextSec.start;
        *outSize  = g_CachedTextSec.size;
        ReleaseSRWLockShared(&g_AobCacheLock);
        return *outStart != nullptr;
    }
    ReleaseSRWLockShared(&g_AobCacheLock);

    AcquireSRWLockExclusive(&g_AobCacheLock);
    if (!g_CachedTextInit) {
        g_CachedTextSec  = GetTextSection(GetModuleHandleW(nullptr));
        g_CachedTextInit = true;
    }
    *outStart = g_CachedTextSec.start;
    *outSize  = g_CachedTextSec.size;
    ReleaseSRWLockExclusive(&g_AobCacheLock);
    return *outStart != nullptr;
}

static void ShowPluginToast(const wchar_t* text);

static void PluginHost_ShowToast(const wchar_t* msg) {
    ShowPluginToast(msg);
}

static EdPluginHostApi MakePluginHostApi() {
    EdPluginHostApi api{};
    api.apiVersion         = ED_PLUGIN_API_VERSION;
    api.LogLine            = &PluginHost_LogLine;
    api.IsOverlayRussian   = &PluginHost_IsOverlayRussian;
    api.IsOverlayOpen      = &PluginHost_IsOverlayOpen;
    api.structSize         = static_cast<uint32_t>(sizeof(EdPluginHostApi));
    api.GetGameVersion     = &PluginHost_GetGameVersion;
    api.FindPattern        = &PluginHost_FindPattern;
    api.ShowToast          = &PluginHost_ShowToast;
    api.GetGameTextSection = &PluginHost_GetGameTextSection;
    return api;
}

static void DiscoverAndLoadPluginsOnce() {
    AcquireSRWLockExclusive(&g_PluginDiscoverLock);
    if (InterlockedCompareExchange(&g_PluginsDiscovered, 0, 0) != 0) {
        ReleaseSRWLockExclusive(&g_PluginDiscoverLock);
        return;
    }

    wchar_t baseDir[MAX_PATH] = {};
    if (!GetModuleFileNameW(g_SelfModule, baseDir, MAX_PATH)) {
        InterlockedExchange(&g_PluginsDiscovered, 1);
        ReleaseSRWLockExclusive(&g_PluginDiscoverLock);
        return;
    }
    wchar_t* slash = wcsrchr(baseDir, L'\\');
    if (!slash) {
        InterlockedExchange(&g_PluginsDiscovered, 1);
        ReleaseSRWLockExclusive(&g_PluginDiscoverLock);
        return;
    }
    *slash = L'\0';

    const EdPluginHostApi api = MakePluginHostApi();
    const edplug::LoaderBackend backend = edplug::MakeWin32Backend(&PluginHost_LogLine);
    bool cfgDirty = false;
    g_PluginMgr.DiscoverAndLoad(baseDir, api, backend, g_PluginEnabledCfg, &cfgDirty);
    if (cfgDirty) {
        SaveOverlayConfig();
    }

    for (const auto& lp : g_PluginMgr.Plugins()) {
        const int hkOk  = lp.SafeHooksInstalled();
        const int hkTot = lp.SafeHooksTotal();
        LogMsg("[plugins] Loaded '%s' v%s (enabled=%d, hooks=%d/%d, opts=%d)",
               lp.id.c_str(), lp.version.c_str(), lp.enabled ? 1 : 0,
               hkOk, hkTot, lp.SafeOptionCount());
    }
    LogMsg("[plugins] Discovery complete: %zu loaded, %zu failed.",
           g_PluginMgr.Plugins().size(), g_PluginMgr.FailedPlugins().size());
    InterlockedExchange(&g_PluginsDiscovered, 1);
    ReleaseSRWLockExclusive(&g_PluginDiscoverLock);
}

// ============================================================================
// Toast notification (non-activating 1.5s popup for plugin hotkeys / reload / API)
// ============================================================================
static constexpr UINT kMsgShowToast = WM_APP + 10;
static SRWLOCK        g_ToastLock   = SRWLOCK_INIT;
static wchar_t        g_ToastText[160] = {};

static void ShowPluginToast(const wchar_t* text) {
    if (!g_ToastHwnd || !text || !text[0]) return;
    AcquireSRWLockExclusive(&g_ToastLock);
    wcsncpy_s(g_ToastText, text, _TRUNCATE);
    ReleaseSRWLockExclusive(&g_ToastLock);
    PostMessageW(g_ToastHwnd, kMsgShowToast, 0, 0);
}

static LRESULT CALLBACK ToastWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    static HFONT s_ToastFont = nullptr;
    switch (msg) {
        case WM_CREATE:
            s_ToastFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            return 0;
        case kMsgShowToast: {
            constexpr int kToastW = 290;
            constexpr int kToastH = 32;
            POINT refPt = { g_OverlayX + 10, g_OverlayY + 10 };
            HMONITOR mon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            int tx = 20, ty = 20;
            if (mon && GetMonitorInfoW(mon, &mi)) {
                tx = mi.rcWork.right - kToastW - 18;
                ty = mi.rcWork.top + 18;
            }
            SetWindowPos(hwnd, HWND_TOPMOST, tx, ty, kToastW, kToastH,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(hwnd, nullptr, FALSE);
            SetTimer(hwnd, 2, 1500, nullptr);
            return 0;
        }
        case WM_TIMER:
            if (wp == 2) {
                KillTimer(hwnd, 2);
                ShowWindow(hwnd, SW_HIDE);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC screenDc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int cw = rc.right - rc.left;
            const int ch = rc.bottom - rc.top;
            HDC hdc = CreateCompatibleDC(screenDc);
            HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw > 0 ? cw : 1, ch > 0 ? ch : 1);
            HGDIOBJ oldBmp = SelectObject(hdc, bmp);
            HBRUSH bg = CreateSolidBrush(RGB(18, 22, 30));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);
            HBRUSH br = CreateSolidBrush(RGB(255, 113, 0));
            FrameRect(hdc, &rc, br);
            RECT bar = { 1, 1, 5, rc.bottom - 1 };
            FillRect(hdc, &bar, br);
            DeleteObject(br);

            wchar_t localTxt[160] = {};
            AcquireSRWLockShared(&g_ToastLock);
            wcsncpy_s(localTxt, g_ToastText, _TRUNCATE);
            ReleaseSRWLockShared(&g_ToastLock);

            SetBkMode(hdc, TRANSPARENT);
            SelectObject(hdc, s_ToastFont);
            SetTextColor(hdc, RGB(240, 244, 248));
            RECT txtRc = { 12, 0, rc.right - 8, rc.bottom };
            DrawTextW(hdc, localTxt, -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (cw > 0 && ch > 0) {
                BitBlt(screenDc, 0, 0, cw, ch, hdc, 0, 0, SRCCOPY);
            }
            SelectObject(hdc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 2);
            if (s_ToastFont) DeleteObject(s_ToastFont);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void OpenPluginFolder(const std::wstring& fullPath) {
    if (fullPath.empty()) return;
    std::wstring cmd = L"explorer.exe /select,\"" + fullPath + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static constexpr int kOvW             = 304;
static constexpr int kSideW           = 256;
static constexpr int kOvStaticItems   = 10; // items 0..9
static constexpr int kOvPluginStartY  = 298;
static constexpr int kOvRowH          = 24;
static constexpr int kOvFailRowH      = 19;
static constexpr RECT kRcTitle      = { 1, 1, kOvW - 1, 25 };
static constexpr RECT kRcChkLoc     = { 10, 52, kOvW - 10, 74 };
static constexpr RECT kRcChkRaw     = { 10, 76, kOvW - 10, 98 };
static constexpr RECT kRcChkAuto    = { 10, 100, kOvW - 10, 122 };
static constexpr RECT kRcChkFov     = { 10, 124, kOvW - 10, 146 };
static constexpr RECT kRcFovStep    = { 10, 148, kOvW - 10, 170 };
static constexpr RECT kRcFovDec     = { kOvW - 96, 148, kOvW - 68, 170 };
static constexpr RECT kRcFovInc     = { kOvW - 38, 148, kOvW - 10, 170 };
static constexpr RECT kRcLangRow    = { 10, 172, kOvW - 10, 194 };
static constexpr RECT kRcChkFont    = { 10, 196, kOvW - 10, 218 };
static constexpr RECT kRcChkNoSq    = { 10, 220, kOvW - 10, 242 };
static constexpr RECT kRcChkEnKey   = { 10, 244, kOvW - 10, 266 };
static constexpr RECT kRcOvLangRow  = { 10, 268, kOvW - 10, 290 };
static constexpr RECT kRcOvLangDec  = { kOvW - 96, 268, kOvW - 68, 290 };

// Side panel & hotkey capture state (overlay thread only)
static int  g_SidePluginIdx          = -1;
static bool g_FocusSide              = false;
static int  g_SideSelected           = 0;
static int  g_CaptureHotkeyPluginIdx = -1;

static int GetPluginRowCount() {
    return g_PluginMgr.Plugins().empty() ? 1 : static_cast<int>(g_PluginMgr.Plugins().size());
}

static int GetFailedSectionHeight() {
    const size_t nf = g_PluginMgr.FailedPlugins().size();
    return (nf > 0) ? (16 + static_cast<int>(nf) * kOvFailRowH + 4) : 0;
}

static int GetOvItemCount() {
    // 9 static items (0..8) + loaded plugins + 1 Reload JSON button
    return kOvStaticItems + static_cast<int>(g_PluginMgr.Plugins().size()) + 1;
}

static int GetOvReloadBtnIdx() {
    return kOvStaticItems + static_cast<int>(g_PluginMgr.Plugins().size());
}

static RECT GetPluginRowRect(int idx) {
    const int y = kOvPluginStartY + 14 + idx * kOvRowH;
    return RECT{ 10, y, kOvW - 10, y + 22 };
}

static int GetFailedSectionTopY() {
    return kOvPluginStartY + 14 + GetPluginRowCount() * kOvRowH + 4;
}

static RECT GetReloadBtnRect() {
    const int y = kOvPluginStartY + 14 + GetPluginRowCount() * kOvRowH + GetFailedSectionHeight() + 8;
    return RECT{ 10, y, 144, y + 28 };
}

static int GetSideItemCount() {
    if (g_SidePluginIdx < 0 || g_SidePluginIdx >= static_cast<int>(g_PluginMgr.Plugins().size())) {
        return 0;
    }
    const int optCnt = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)].SafeOptionCount();
    return optCnt + 3; // plugin options + [Hotkey, Reload, Open folder]
}

static RECT GetSideRowRect(int sideIdx, int optCnt) {
    const int x0 = kOvW + 10;
    const int x1 = kOvW + kSideW - 10;
    const int extraGap = (optCnt > 0 && sideIdx >= optCnt) ? 10 : 0;
    const int y = 34 + sideIdx * kOvRowH + extraGap;
    return RECT{ x0, y, x1, y + 22 };
}

static int GetOverlayWidth() {
    return (g_SidePluginIdx >= 0 && g_SidePluginIdx < static_cast<int>(g_PluginMgr.Plugins().size()))
        ? (kOvW + kSideW)
        : kOvW;
}

static int GetOverlayHeight() {
    const RECT rel = GetReloadBtnRect();
    int h = rel.bottom + 36;
    const int sideCnt = GetSideItemCount();
    if (sideCnt > 0) {
        const int optCnt = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)].SafeOptionCount();
        const RECT lastSide = GetSideRowRect(sideCnt - 1, optCnt);
        if (lastSide.bottom + 24 > h) h = lastSide.bottom + 24;
    }
    return h;
}

static void DrawCheckboxRow(HDC hdc, HFONT font, const RECT& rc, bool checked, bool dimmed, bool selected, const wchar_t* label) {
    if (selected) {
        RECT hi = { rc.left - 4, rc.top, rc.right + 4, rc.bottom };
        HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
        FillRect(hdc, &hi, hiBg);
        DeleteObject(hiBg);
        RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
        HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
        FillRect(hdc, &bar, barBr);
        DeleteObject(barBr);
    }

    RECT box = { rc.left + 2, rc.top + 3, rc.left + 17, rc.top + 18 };
    HBRUSH boxBg = CreateSolidBrush(checked ? (dimmed ? RGB(90, 55, 20) : RGB(255, 113, 0)) : RGB(26, 30, 38));
    FillRect(hdc, &box, boxBg);
    DeleteObject(boxBg);

    HBRUSH boxBr = CreateSolidBrush(dimmed ? RGB(110, 75, 40) : RGB(255, 113, 0));
    FrameRect(hdc, &box, boxBr);
    DeleteObject(boxBr);

    if (checked) {
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(16, 20, 26));
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        MoveToEx(hdc, box.left + 3, box.top + 7, nullptr);
        LineTo(hdc, box.left + 6, box.top + 11);
        LineTo(hdc, box.left + 12, box.top + 4);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, dimmed ? RGB(130, 136, 146) : (selected ? RGB(255, 200, 130) : RGB(236, 240, 245)));
    RECT txtRc = { box.right + 8, rc.top + 2, rc.right, rc.bottom };
    DrawTextW(hdc, label, -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void AdjustUiFovCurve(float delta) {
    float v = g_UiCurveDeltaZ + delta;
    if (v < 0.0f) v = 0.0f;
    if (v > 0.35f) v = 0.35f;
    v = static_cast<float>(static_cast<int>(v * 100.0f + 0.5f)) / 100.0f;
    g_UiCurveDeltaZ = v;
    SaveOverlayConfig();
}

static void ActivateOverlayItem(int idx, int dir = 0) {
    switch (idx) {
        case 0:
            InterlockedExchange(&g_CfgEnableLoc, g_CfgEnableLoc ? 0 : 1);
            ApplyLocActiveState();
            SaveOverlayConfig();
            break;
        case 1:
            InterlockedExchange(&g_CfgEnableRaw, g_CfgEnableRaw ? 0 : 1);
            SaveOverlayConfig();
            break;
        case 2:
            InterlockedExchange(&g_CfgAutoRuOnly, g_CfgAutoRuOnly ? 0 : 1);
            ApplyLocActiveState();
            SaveOverlayConfig();
            break;
        case 3:
            InterlockedExchange(&g_CfgClampFov, g_CfgClampFov ? 0 : 1);
            SaveOverlayConfig();
            break;
        case 4:
            if (dir < 0) AdjustUiFovCurve(-0.01f);
            else if (dir > 0) AdjustUiFovCurve(+0.01f);
            else { g_UiCurveDeltaZ = 0.15f; SaveOverlayConfig(); }
            break;
        case 5:
            g_CfgUiLangExplicit = true;
            InterlockedExchange(&g_CfgUiLangEn, g_CfgUiLangEn ? 0 : 1);
            ApplyLocActiveState();
            SaveOverlayConfig();
            break;
        case 6:
            InterlockedExchange(&g_CfgCustomFonts, g_CfgCustomFonts ? 0 : 1);
            SaveOverlayConfig();
            break;
        case 7:
            InterlockedExchange(&g_CfgDisableFontFix, g_CfgDisableFontFix ? 0 : 1);
            SaveOverlayConfig();
            break;
        case 8:
            InterlockedExchange(&g_CfgEnKeyHints, g_CfgEnKeyHints ? 0 : 1);
            SaveOverlayConfig();
            break;
        case 9: {
            LONG next = (dir < 0) ? ((g_CfgOverlayLang + 2) % 3) : ((g_CfgOverlayLang + 1) % 3);
            InterlockedExchange(&g_CfgOverlayLang, next);
            SaveOverlayConfig();
            break;
        }
        default: {
            const int reloadIdx = GetOvReloadBtnIdx();
            if (idx >= kOvStaticItems && idx < reloadIdx) {
                g_PluginMgr.Toggle(static_cast<size_t>(idx - kOvStaticItems), g_PluginEnabledCfg);
                SaveOverlayConfig();
            } else if (idx == reloadIdx) {
                ReloadAllPatches();
            }
            break;
        }
    }
}

static void ClampOverlayToMonitor(HWND hwnd) {
    const int ovW = GetOverlayWidth();
    const int ovH = GetOverlayHeight();
    POINT pt = { g_OverlayX + ovW / 2, g_OverlayY + ovH / 2 };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const RECT& wa = mi.rcWork;
        int x = g_OverlayX;
        int y = g_OverlayY;
        if (x + ovW > wa.right)  x = wa.right - ovW;
        if (y + ovH > wa.bottom) y = wa.bottom - ovH;
        if (x < wa.left)         x = wa.left;
        if (y < wa.top)          y = wa.top;
        if (x != g_OverlayX || y != g_OverlayY) {
            g_OverlayX = x;
            g_OverlayY = y;
            if (hwnd) {
                SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            SaveOverlayConfig();
        }
    }
}

static void UpdateOverlayWindowSize(HWND hwnd) {
    if (!hwnd) return;
    SetWindowPos(hwnd, nullptr, 0, 0, GetOverlayWidth(), GetOverlayHeight(),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ClampOverlayToMonitor(hwnd);
}

static void OpenOverlay(HWND hwnd) {
    RefreshAvailableFiles();
    UpdateOverlayWindowSize(hwnd);
    InterlockedExchange(&g_OverlayVisible, 1);
    g_PluginMgr.NotifyOverlayToggled(true);
    ShowWindow(hwnd, SW_SHOW);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void CloseOverlay(HWND hwnd, bool restoreGameFocus) {
    g_CaptureHotkeyPluginIdx = -1;
    InterlockedExchange(&g_OverlayVisible, 0);
    g_PluginMgr.NotifyOverlayToggled(false);
    ShowWindow(hwnd, SW_HIDE);
    if (restoreGameFocus && g_GameHwnd && IsWindow(g_GameHwnd)) {
        SetForegroundWindow(g_GameHwnd);
    }
}

static void FormatHotkeyName(int vk, wchar_t outBuf[24]) {
    if (vk >= VK_F1 && vk <= VK_F24) {
        swprintf_s(outBuf, 24, L"F%d", (vk - VK_F1) + 1);
        return;
    }
    UINT sc = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    if (sc != 0) {
        LONG lParam = static_cast<LONG>(sc << 16);
        switch (vk) {
            case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
            case VK_PRIOR:  case VK_NEXT:   case VK_LEFT: case VK_RIGHT:
            case VK_UP:     case VK_DOWN:   case VK_DIVIDE: case VK_NUMLOCK:
            case VK_RCONTROL: case VK_RMENU:
                lParam |= (1L << 24);
                break;
            default:
                break;
        }
        if (GetKeyNameTextW(lParam, outBuf, 24) > 0) {
            return;
        }
    }
    swprintf_s(outBuf, 24, L"VK %d", vk);
}

static bool IsModifierVk(WPARAM wp) {
    switch (wp) {
        case VK_SHIFT: case VK_CONTROL: case VK_MENU:
        case VK_LSHIFT: case VK_RSHIFT:
        case VK_LCONTROL: case VK_RCONTROL:
        case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return true;
        default:
            return false;
    }
}

static void ReloadPluginAt(int pluginIdx, HWND hwnd) {
    if (pluginIdx < 0 || pluginIdx >= static_cast<int>(g_PluginMgr.Plugins().size())) return;
    const bool ruUi = IsOverlayRussian();
    const std::string  oldId   = g_PluginMgr.Plugins()[static_cast<size_t>(pluginIdx)].id;
    const std::wstring oldName = ruUi
        ? g_PluginMgr.Plugins()[static_cast<size_t>(pluginIdx)].nameRu
        : g_PluginMgr.Plugins()[static_cast<size_t>(pluginIdx)].nameEn;

    const EdPluginHostApi api = MakePluginHostApi();
    const edplug::LoaderBackend backend = edplug::MakeWin32Backend(&PluginHost_LogLine);
    bool cfgDirty = false;
    const bool ok = g_PluginMgr.Reload(static_cast<size_t>(pluginIdx), api, backend, g_PluginEnabledCfg, &cfgDirty);
    if (cfgDirty) SaveOverlayConfig();

    if (ok) {
        int newIdx = -1;
        for (int i = 0; i < static_cast<int>(g_PluginMgr.Plugins().size()); ++i) {
            if (g_PluginMgr.Plugins()[static_cast<size_t>(i)].id == oldId) {
                newIdx = i;
                break;
            }
        }
        if (g_SidePluginIdx == pluginIdx) {
            g_SidePluginIdx = newIdx;
            if (newIdx < 0) g_FocusSide = false;
            else {
                const int sc = GetSideItemCount();
                if (g_SideSelected >= sc) g_SideSelected = (sc > 0) ? (sc - 1) : 0;
            }
        }
        wchar_t msg[160] = {};
        swprintf_s(msg, ruUi ? L"%s: перезагружен" : L"%s: reloaded", oldName.c_str());
        ShowPluginToast(msg);
    } else {
        if (g_SidePluginIdx == pluginIdx) {
            g_SidePluginIdx = -1;
            g_FocusSide = false;
        }
        wchar_t msg[160] = {};
        swprintf_s(msg, ruUi ? L"%s: ошибка перезагрузки" : L"%s: reload failed", oldName.c_str());
        ShowPluginToast(msg);
    }
    UpdateOverlayWindowSize(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void ActivateSideItem(int sideIdx, int dir, HWND hwnd) {
    if (g_SidePluginIdx < 0 || g_SidePluginIdx >= static_cast<int>(g_PluginMgr.Plugins().size())) return;
    const auto& p = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)];
    const int optCnt = p.SafeOptionCount();
    if (sideIdx >= 0 && sideIdx < optCnt) {
        EdPluginOption opt{};
        if (p.SafeGetOption(sideIdx, &opt) && opt.type == ED_OPT_TEXT) {
            const bool ruUi = IsOverlayRussian();
            ShowPluginToast(ruUi ? L"Текст настраивается в ED-Switcher" : L"Edit text fields in ED-Switcher");
        } else {
            p.SafeStepOption(sideIdx, dir);
        }
    } else if (sideIdx == optCnt) {
        // Hotkey bind
        g_CaptureHotkeyPluginIdx = g_SidePluginIdx;
    } else if (sideIdx == optCnt + 1) {
        // Reload plugin
        ReloadPluginAt(g_SidePluginIdx, hwnd);
    } else if (sideIdx == optCnt + 2) {
        // Open plugin folder
        OpenPluginFolder(p.fullPath);
    }
}

static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    static HFONT s_Font = nullptr;
    static HFONT s_FontBold = nullptr;
    static HFONT s_FontSmall = nullptr;
    static int   s_Selected = 0;
    static bool  s_HkWasDown = false;

    switch (msg) {
        case WM_CREATE: {
            s_Font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            s_FontBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            s_FontSmall = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            SetTimer(hwnd, 1, 50, nullptr);
            return 0;
        }
        case WM_TIMER: {
            HWND fg = GetForegroundWindow();
            DWORD fgPid = 0;
            if (fg) GetWindowThreadProcessId(fg, &fgPid);
            const bool ourProcFocused = (fgPid == GetCurrentProcessId());

            if (ourProcFocused && fg != hwnd && fg != g_ToastHwnd) {
                g_GameHwnd = fg;
            }

            if (ourProcFocused) {
                bool hkDown = (GetAsyncKeyState(g_OverlayHotkeyVk) & 0x8000) != 0;
                if (hkDown && !s_HkWasDown && g_CaptureHotkeyPluginIdx < 0) {
                    if (g_OverlayVisible) {
                        CloseOverlay(hwnd, true);
                    } else {
                        OpenOverlay(hwnd);
                    }
                }
                s_HkWasDown = hkDown;

                // Centralized plugin hotkeys (active in-game when F6 overlay is closed)
                if (!g_OverlayVisible && !g_PluginHotkeys.empty()) {
                    const auto& plugins = g_PluginMgr.Plugins();
                    for (size_t i = 0; i < plugins.size(); ++i) {
                        auto it = g_PluginHotkeys.find(plugins[i].id);
                        if (it == g_PluginHotkeys.end() || it->second < 8 || it->second > 254) continue;
                        const bool down = (GetAsyncKeyState(it->second) & 0x8000) != 0;
                        bool& wasDown = g_PluginHkWasDown[plugins[i].id];
                        if (down && !wasDown) {
                            g_PluginMgr.Toggle(i, g_PluginEnabledCfg);
                            SaveOverlayConfig();
                            const bool ruUi = IsOverlayRussian();
                            const wchar_t* pname = ruUi ? plugins[i].nameRu.c_str() : plugins[i].nameEn.c_str();
                            const wchar_t* stStr = ruUi
                                ? (plugins[i].enabled ? L"ВКЛ" : L"ВЫКЛ")
                                : (plugins[i].enabled ? L"ON" : L"OFF");
                            wchar_t toastBuf[160] = {};
                            swprintf_s(toastBuf, L"%s: %s", pname, stStr);
                            ShowPluginToast(toastBuf);
                        }
                        wasDown = down;
                    }
                }
            } else {
                s_HkWasDown = false;
                for (auto& kv : g_PluginHkWasDown) kv.second = false;
                if (IsWindowVisible(hwnd)) {
                    CloseOverlay(hwnd, false);
                }
            }
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wp) == WA_INACTIVE && g_OverlayVisible) {
                CloseOverlay(hwnd, false);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            // Hotkey capture mode for a plugin
            if (g_CaptureHotkeyPluginIdx >= 0) {
                if (IsModifierVk(wp)) return 0;
                if (g_CaptureHotkeyPluginIdx < static_cast<int>(g_PluginMgr.Plugins().size())) {
                    const std::string& pid = g_PluginMgr.Plugins()[static_cast<size_t>(g_CaptureHotkeyPluginIdx)].id;
                    if (wp == VK_ESCAPE) {
                        g_PluginHotkeys.erase(pid);
                        g_PluginHkWasDown.erase(pid);
                        SaveOverlayConfig();
                    } else if (wp >= 8 && wp <= 254 && static_cast<int>(wp) != g_OverlayHotkeyVk) {
                        g_PluginHotkeys[pid] = static_cast<int>(wp);
                        g_PluginHkWasDown[pid] = true;
                        SaveOverlayConfig();
                    }
                }
                g_CaptureHotkeyPluginIdx = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            // Side panel keyboard navigation
            if (g_FocusSide && g_SidePluginIdx >= 0) {
                const int sideCnt = GetSideItemCount();
                if (sideCnt <= 0) {
                    g_FocusSide = false;
                    g_SidePluginIdx = -1;
                    UpdateOverlayWindowSize(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                const auto& p = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)];
                const int optCnt = p.SafeOptionCount();
                if (wp == VK_UP) {
                    g_SideSelected = (g_SideSelected + sideCnt - 1) % sideCnt;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (wp == VK_DOWN) {
                    g_SideSelected = (g_SideSelected + 1) % sideCnt;
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (wp == VK_LEFT) {
                    bool handledChoice = false;
                    if (g_SideSelected < optCnt) {
                        EdPluginOption opt{};
                        if (p.SafeGetOption(g_SideSelected, &opt) && opt.type == ED_OPT_CHOICE) {
                            ActivateSideItem(g_SideSelected, -1, hwnd);
                            handledChoice = true;
                        }
                    }
                    if (!handledChoice) {
                        g_FocusSide = false;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (wp == VK_RIGHT) {
                    if (g_SideSelected < optCnt) {
                        EdPluginOption opt{};
                        if (p.SafeGetOption(g_SideSelected, &opt) && opt.type == ED_OPT_CHOICE) {
                            ActivateSideItem(g_SideSelected, +1, hwnd);
                        }
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (wp == VK_RETURN || wp == VK_SPACE) {
                    ActivateSideItem(g_SideSelected, 0, hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else if (wp == VK_ESCAPE) {
                    g_FocusSide = false;
                    g_SidePluginIdx = -1;
                    UpdateOverlayWindowSize(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }

            // Main column keyboard navigation
            const int itemCnt = GetOvItemCount();
            if (s_Selected >= itemCnt) s_Selected = itemCnt - 1;
            const int reloadIdx = GetOvReloadBtnIdx();
            const bool onPlugin = (s_Selected >= kOvStaticItems && s_Selected < reloadIdx);
            const int pluginIdx = onPlugin ? (s_Selected - kOvStaticItems) : -1;

            if (wp == VK_UP) {
                s_Selected = (s_Selected + itemCnt - 1) % itemCnt;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_DOWN) {
                s_Selected = (s_Selected + 1) % itemCnt;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_LEFT) {
                if (onPlugin && g_SidePluginIdx >= 0) {
                    g_SidePluginIdx = -1;
                    g_FocusSide = false;
                    UpdateOverlayWindowSize(hwnd);
                } else {
                    ActivateOverlayItem(s_Selected, -1);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_RIGHT) {
                if (onPlugin) {
                    g_SidePluginIdx = pluginIdx;
                    g_FocusSide = true;
                    g_SideSelected = 0;
                    UpdateOverlayWindowSize(hwnd);
                } else {
                    ActivateOverlayItem(s_Selected, +1);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_RETURN || wp == VK_SPACE) {
                ActivateOverlayItem(s_Selected, 0);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (onPlugin && wp == 'R') {
                ReloadPluginAt(pluginIdx, hwnd);
            } else if (onPlugin && wp == 'H') {
                g_CaptureHotkeyPluginIdx = pluginIdx;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (onPlugin && wp == 'O') {
                OpenPluginFolder(g_PluginMgr.Plugins()[static_cast<size_t>(pluginIdx)].fullPath);
            } else if (wp == VK_ESCAPE) {
                if (g_SidePluginIdx >= 0) {
                    g_SidePluginIdx = -1;
                    g_FocusSide = false;
                    UpdateOverlayWindowSize(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    CloseOverlay(hwnd, true);
                }
            }
            return 0;
        }
        case WM_NCHITTEST: {
            POINT pt = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
            ScreenToClient(hwnd, &pt);
            RECT titleRc = { 1, 1, GetOverlayWidth() - 1, 25 };
            if (PtInRect(&titleRc, pt)) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_EXITSIZEMOVE: {
            RECT wr{};
            if (GetWindowRect(hwnd, &wr)) {
                g_OverlayX = wr.left;
                g_OverlayY = wr.top;
                SaveOverlayConfig();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            POINT pt = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
            for (int i = 0; i < static_cast<int>(g_PluginMgr.Plugins().size()); ++i) {
                const RECT rcP = GetPluginRowRect(i);
                if (PtInRect(&rcP, pt)) {
                    s_Selected = kOvStaticItems + i;
                    ReloadPluginAt(i, hwnd);
                    break;
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
            g_CaptureHotkeyPluginIdx = -1;

            // Click inside side panel
            if (g_SidePluginIdx >= 0 && pt.x >= kOvW &&
                g_SidePluginIdx < static_cast<int>(g_PluginMgr.Plugins().size())) {
                g_FocusSide = true;
                const auto& p = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)];
                const int optCnt = p.SafeOptionCount();
                const int sideCnt = optCnt + 3;
                for (int si = 0; si < sideCnt; ++si) {
                    const RECT rcS = GetSideRowRect(si, optCnt);
                    if (PtInRect(&rcS, pt)) {
                        g_SideSelected = si;
                        int dir = 0;
                        if (si < optCnt) {
                            EdPluginOption opt{};
                            if (p.SafeGetOption(si, &opt) && opt.type == ED_OPT_CHOICE) {
                                const int valMid = rcS.right - 44;
                                dir = (pt.x < valMid) ? -1 : +1;
                            }
                        }
                        ActivateSideItem(si, dir, hwnd);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        break;
                    }
                }
                return 0;
            }

            g_FocusSide = false;
            if (PtInRect(&kRcChkLoc, pt)) {
                s_Selected = 0;
                ActivateOverlayItem(0);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkRaw, pt)) {
                s_Selected = 1;
                ActivateOverlayItem(1);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkAuto, pt)) {
                s_Selected = 2;
                ActivateOverlayItem(2);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkFov, pt)) {
                s_Selected = 3;
                ActivateOverlayItem(3);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcFovDec, pt)) {
                s_Selected = 4;
                ActivateOverlayItem(4, -1);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcFovInc, pt)) {
                s_Selected = 4;
                ActivateOverlayItem(4, +1);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcFovStep, pt)) {
                s_Selected = 4;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcLangRow, pt)) {
                s_Selected = 5;
                ActivateOverlayItem(5);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkFont, pt)) {
                s_Selected = 6;
                ActivateOverlayItem(6);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkNoSq, pt)) {
                s_Selected = 7;
                ActivateOverlayItem(7);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcChkEnKey, pt)) {
                s_Selected = 8;
                ActivateOverlayItem(8);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcOvLangDec, pt)) {
                s_Selected = 9;
                ActivateOverlayItem(9, -1);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (PtInRect(&kRcOvLangRow, pt)) {
                s_Selected = 9;
                ActivateOverlayItem(9, +1);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                const RECT rcRel = GetReloadBtnRect();
                if (PtInRect(&rcRel, pt)) {
                    s_Selected = GetOvReloadBtnIdx();
                    ActivateOverlayItem(s_Selected);
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    for (int i = 0; i < static_cast<int>(g_PluginMgr.Plugins().size()); ++i) {
                        const RECT rcP = GetPluginRowRect(i);
                        if (PtInRect(&rcP, pt)) {
                            s_Selected = kOvStaticItems + i;
                            // Clicking the right-side arrow area opens/toggles the side panel
                            if (pt.x >= rcP.right - 22) {
                                if (g_SidePluginIdx == i) {
                                    g_SidePluginIdx = -1;
                                    g_FocusSide = false;
                                } else {
                                    g_SidePluginIdx = i;
                                    g_FocusSide = true;
                                    g_SideSelected = 0;
                                }
                                UpdateOverlayWindowSize(hwnd);
                            } else {
                                ActivateOverlayItem(s_Selected);
                            }
                            InvalidateRect(hwnd, nullptr, FALSE);
                            break;
                        }
                    }
                }
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC screenDc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int cw = rc.right - rc.left;
            const int ch = rc.bottom - rc.top;
            HDC hdc = CreateCompatibleDC(screenDc);
            HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw > 0 ? cw : 1, ch > 0 ? ch : 1);
            HGDIOBJ oldBmp = SelectObject(hdc, bmp);
            const bool ruUi = IsOverlayRussian();
            const bool hasSide = (g_SidePluginIdx >= 0 &&
                                  g_SidePluginIdx < static_cast<int>(g_PluginMgr.Plugins().size()));

            // Background & orange border
            HBRUSH bg = CreateSolidBrush(RGB(16, 20, 26));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            RECT titleFull = { 1, 1, rc.right - 1, 25 };
            HBRUSH titleBg = CreateSolidBrush(RGB(42, 23, 8));
            FillRect(hdc, &titleFull, titleBg);
            DeleteObject(titleBg);

            HBRUSH border = CreateSolidBrush(RGB(255, 113, 0));
            FrameRect(hdc, &rc, border);
            DeleteObject(border);

            SetBkMode(hdc, TRANSPARENT);
            SelectObject(hdc, s_FontBold);
            SetTextColor(hdc, RGB(255, 140, 30));
            RECT tLeft = { 10, 3, 185, 23 };
            DrawTextW(hdc, L"ED RU FIX v" ED_FIX_VER_WSTR, -1, &tLeft, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, s_Font);
            SetTextColor(hdc, RGB(170, 178, 190));
            RECT tRight = { 185, 3, kOvW - 10, 23 };
            wchar_t keyName[24] = {};
            FormatHotkeyName(g_OverlayHotkeyVk, keyName);
            wchar_t hkLabel[48] = {};
            swprintf_s(hkLabel, L"[%s] %s", keyName, ruUi ? L"скрыть" : L"hide");
            DrawTextW(hdc, hkLabel, -1, &tRight, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            // Client language + always-visible hook health counter
            const LONG isRu = g_ClientIsRussian;
            const bool autoBlocked = (g_CfgAutoRuOnly && isRu == 0);
            const LONG hooksOk = g_HooksInstalled;
            if (hooksOk < kHooksTotal) {
                wchar_t warnBuf[96] = {};
                swprintf_s(warnBuf,
                           ruUi ? L"⚠ Хуки: %ld/%ld (нужно обновление!)"
                                : L"⚠ Hooks: %ld/%ld (update mod!)",
                           hooksOk, kHooksTotal);
                SetTextColor(hdc, RGB(255, 95, 75));
                RECT rcStat = { 10, 29, kOvW - 10, 47 };
                DrawTextW(hdc, warnBuf, -1, &rcStat, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            } else {
                const wchar_t* statusStr = ruUi
                    ? ((isRu == 1) ? L"Клиент: RU (активно)" :
                       (isRu == 0) ? (autoBlocked ? L"Клиент: EN (авто-выкл)" : L"Клиент: EN (принуд. вкл)") :
                                     L"Клиент: определение...")
                    : ((isRu == 1) ? L"Client: RU (active)" :
                       (isRu == 0) ? (autoBlocked ? L"Client: EN (auto-off)" : L"Client: EN (forced on)") :
                                     L"Client: detecting...");
                SetTextColor(hdc, autoBlocked ? RGB(230, 170, 70) : RGB(120, 210, 150));
                RECT rcStatL = { 10, 29, kOvW - 92, 47 };
                DrawTextW(hdc, statusStr, -1, &rcStatL, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                wchar_t hkCntBuf[32] = {};
                swprintf_s(hkCntBuf, ruUi ? L"Хуки: %ld/%ld" : L"Hooks: %ld/%ld", hooksOk, kHooksTotal);
                SetTextColor(hdc, RGB(120, 210, 150));
                RECT rcStatR = { kOvW - 92, 29, kOvW - 10, 47 };
                DrawTextW(hdc, hkCntBuf, -1, &rcStatR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }

            // Checkboxes
            const bool mainFocus = !g_FocusSide;
            DrawCheckboxRow(hdc, s_Font, kRcChkLoc,  g_CfgEnableLoc != 0,  autoBlocked, mainFocus && s_Selected == 0,
                            ruUi ? L"Патч локализации (:txt)" : L"Localization patch (:txt)");
            DrawCheckboxRow(hdc, s_Font, kRcChkRaw,  g_CfgEnableRaw != 0,  autoBlocked, mainFocus && s_Selected == 1,
                            ruUi ? L"3D-табло и сырые строки" : L"3D signs & raw strings");
            DrawCheckboxRow(hdc, s_Font, kRcChkAuto, g_CfgAutoRuOnly != 0, false,       mainFocus && s_Selected == 2,
                            ruUi ? L"Только для RU-клиента (авто)" : L"RU client only (auto)");
            DrawCheckboxRow(hdc, s_Font, kRcChkFov,  g_CfgClampFov != 0,   false,       mainFocus && s_Selected == 3,
                            ruUi ? L"Фикс UI при высоком FOV" : L"High-FOV UI edge fix");

            // Live UI FOV curve stepper row (item #4)
            if (mainFocus && s_Selected == 4) {
                RECT hi = { kRcFovStep.left - 4, kRcFovStep.top, kRcFovStep.right + 4, kRcFovStep.bottom };
                HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
                FillRect(hdc, &hi, hiBg);
                DeleteObject(hiBg);
                RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
                HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
                FillRect(hdc, &bar, barBr);
                DeleteObject(barBr);
            }
            SelectObject(hdc, s_Font);
            const bool fovDim = (g_CfgClampFov == 0);
            SetTextColor(hdc, fovDim ? RGB(120, 126, 136) : ((mainFocus && s_Selected == 4) ? RGB(255, 200, 130) : RGB(210, 218, 226)));
            RECT rcStepLbl = { kRcFovStep.left + 24, kRcFovStep.top + 1, kRcFovDec.left - 4, kRcFovStep.bottom };
            DrawTextW(hdc, ruUi ? L"Отступ UI (FOV):" : L"UI curve (FOV):", -1, &rcStepLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            wchar_t valBuf[32];
            swprintf_s(valBuf, L"‹ %.2f ›", g_UiCurveDeltaZ);
            SetTextColor(hdc, fovDim ? RGB(120, 126, 136) : RGB(255, 150, 50));
            RECT rcStepVal = { kRcFovDec.left, kRcFovStep.top + 1, kRcFovInc.right, kRcFovStep.bottom };
            DrawTextW(hdc, valBuf, -1, &rcStepVal, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Live UI Language switcher row (item #5)
            if (mainFocus && s_Selected == 5) {
                RECT hi = { kRcLangRow.left - 4, kRcLangRow.top, kRcLangRow.right + 4, kRcLangRow.bottom };
                HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
                FillRect(hdc, &hi, hiBg);
                DeleteObject(hiBg);
                RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
                HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
                FillRect(hdc, &bar, barBr);
                DeleteObject(barBr);
            }
            const bool needEnMissing = (g_CfgUiLangEn != 0 && isRu != 0 && !g_HasEnPackFile);
            const bool needRuMissing = (g_CfgUiLangEn == 0 && isRu == 0 && !g_HasRuPackFile);
            const bool langPackMissing = needEnMissing || needRuMissing;
            SetTextColor(hdc, langPackMissing ? RGB(210, 130, 80) : ((mainFocus && s_Selected == 5) ? RGB(255, 200, 130) : RGB(236, 240, 245)));
            RECT rcLangLbl = { kRcLangRow.left + 4, kRcLangRow.top + 1, kRcFovDec.left - 4, kRcLangRow.bottom };
            const wchar_t* langRowLbl = langPackMissing
                ? (ruUi ? L"Язык UI (нет .bin):" : L"Game UI (no .bin):")
                : (ruUi ? L"Язык UI (релог):"    : L"Game UI (relog):");
            DrawTextW(hdc, langRowLbl, -1, &rcLangLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(hdc, langPackMissing ? RGB(130, 136, 146) : (g_CfgUiLangEn ? RGB(100, 200, 255) : RGB(255, 150, 50)));
            RECT rcLangVal = { kRcFovDec.left, kRcLangRow.top + 1, kRcFovInc.right, kRcLangRow.bottom };
            DrawTextW(hdc, g_CfgUiLangEn ? L"‹ EN ›" : L"‹ RU ›", -1, &rcLangVal, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Custom EN-style font pack checkbox (item #6)
            const bool fontMissing = !g_HasCustomFontsFile;
            const bool fontDisabled = (g_CfgDisableFontFix != 0);
            const bool fontRestartPending = !fontMissing && !fontDisabled && ((g_CfgCustomFonts != 0) != g_CustomFontsActive);
            const wchar_t* fontLbl = fontMissing
                ? (ruUi ? L"Шрифт EN-стиль (нет файла)" : L"EN-style font (no file)")
                : (fontRestartPending
                    ? (ruUi ? L"Шрифт EN-стиль (рестарт*)" : L"EN-style font (restart*)")
                    : (ruUi ? L"Шрифт EN-стиль (рестарт)"  : L"EN-style font (restart)"));
            DrawCheckboxRow(hdc, s_Font, kRcChkFont, g_CfgCustomFonts != 0, fontMissing || fontDisabled, mainFocus && s_Selected == 6, fontLbl);

            // Disable square/font fix checkbox (item #7)
            const bool noSqRestartPending = ((g_CfgDisableFontFix == 0) != g_FontFixActive);
            const wchar_t* noSqLbl = noSqRestartPending
                ? (ruUi ? L"Откл. фикс квадратов (рестарт*)" : L"Disable square fix (restart*)")
                : (ruUi ? L"Откл. фикс квадратов (рестарт)"  : L"Disable square fix (restart)");
            DrawCheckboxRow(hdc, s_Font, kRcChkNoSq, g_CfgDisableFontFix != 0, false, mainFocus && s_Selected == 7, noSqLbl);

            // Force EN keybind hints checkbox (item #8)
            DrawCheckboxRow(hdc, s_Font, kRcChkEnKey, g_CfgEnKeyHints != 0, false, mainFocus && s_Selected == 8,
                            ruUi ? L"Подсказки клавиш только EN" : L"EN-only keybind hints");

            // Overlay Language switcher row (item #9)
            if (mainFocus && s_Selected == 9) {
                RECT hi = { kRcOvLangRow.left - 4, kRcOvLangRow.top, kRcOvLangRow.right + 4, kRcOvLangRow.bottom };
                HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
                FillRect(hdc, &hi, hiBg);
                DeleteObject(hiBg);
                RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
                HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
                FillRect(hdc, &bar, barBr);
                DeleteObject(barBr);
            }
            SelectObject(hdc, s_Font);
            SetTextColor(hdc, (mainFocus && s_Selected == 9) ? RGB(255, 200, 130) : RGB(236, 240, 245));
            RECT rcOvLangLbl = { kRcOvLangRow.left + 4, kRcOvLangRow.top + 1, kRcFovDec.left - 4, kRcOvLangRow.bottom };
            DrawTextW(hdc, ruUi ? L"Язык оверлея:" : L"Overlay lang:", -1, &rcOvLangLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            const LONG ovLang = g_CfgOverlayLang;
            const wchar_t* ovLangVal =
                (ovLang == 1) ? L"‹ RU ›" :
                (ovLang == 2) ? L"‹ EN ›" :
                (ruUi ? L"‹ Авто ›" : L"‹ Auto ›");
            SetTextColor(hdc, (ovLang == 2) ? RGB(100, 200, 255) : (ovLang == 1 ? RGB(255, 150, 50) : RGB(120, 210, 150)));
            RECT rcOvLangVal = { kRcFovDec.left, kRcOvLangRow.top + 1, kRcFovInc.right, kRcOvLangRow.bottom };
            DrawTextW(hdc, ovLangVal, -1, &rcOvLangVal, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Dynamic Plugins section
            {
                RECT divRc = { 10, kOvPluginStartY - 3, kOvW - 10, kOvPluginStartY - 2 };
                HBRUSH divBr = CreateSolidBrush(RGB(56, 44, 32));
                FillRect(hdc, &divRc, divBr);
                DeleteObject(divBr);

                SelectObject(hdc, s_FontSmall);
                SetTextColor(hdc, RGB(190, 140, 86));
                RECT secRc = { 10, kOvPluginStartY - 1, kOvW - 10, kOvPluginStartY + 13 };
                DrawTextW(hdc, ruUi ? L"Дополнения (→ опции, ПКМ/R перезагр.)" : L"Plugins (→ opts, RMB/R reload)",
                          -1, &secRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            if (g_PluginMgr.Plugins().empty()) {
                SelectObject(hdc, s_FontSmall);
                SetTextColor(hdc, RGB(120, 128, 138));
                RECT rcEmpty = GetPluginRowRect(0);
                DrawTextW(hdc, ruUi ? L"Нет плагинов (plugins\\)" : L"No plugins (plugins\\)",
                          -1, &rcEmpty, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            } else {
                const auto& plugins = g_PluginMgr.Plugins();
                for (int i = 0; i < static_cast<int>(plugins.size()); ++i) {
                    const auto& p = plugins[static_cast<size_t>(i)];
                    const RECT rcP = GetPluginRowRect(i);
                    const wchar_t* lbl = ruUi ? p.nameRu.c_str() : p.nameEn.c_str();
                    const int hkTot  = p.SafeHooksTotal();
                    const int hkOk   = p.SafeHooksInstalled();
                    const int optCnt = p.SafeOptionCount();
                    const bool badHooks = (hkTot > 0 && hkOk < hkTot);
                    auto hkIt = g_PluginHotkeys.find(p.id);
                    const bool hasBind = (hkIt != g_PluginHotkeys.end() && hkIt->second >= 8);

                    int rightReserve = 18; // side-panel arrow
                    if (hkTot > 0 || p.versionMismatch) rightReserve += 36;
                    if (hasBind || g_CaptureHotkeyPluginIdx == i) rightReserve += 38;

                    RECT rcRow = rcP;
                    rcRow.right -= rightReserve;
                    DrawCheckboxRow(hdc, s_Font, rcRow, p.enabled, false,
                                    (mainFocus && s_Selected == (kOvStaticItems + i)) || (g_SidePluginIdx == i), lbl);

                    int curRight = rcP.right;
                    // Side-panel indicator arrow (▸)
                    {
                        SelectObject(hdc, s_Font);
                        SetTextColor(hdc, (g_SidePluginIdx == i) ? RGB(255, 160, 50)
                                        : (optCnt > 0 ? RGB(220, 160, 80) : RGB(95, 105, 118)));
                        RECT rcArr = { curRight - 16, rcP.top + 1, curRight, rcP.bottom };
                        DrawTextW(hdc, (g_SidePluginIdx == i) ? L"▾" : L"▸", -1, &rcArr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                        curRight -= 18;
                    }
                    // Hooks / version mismatch badge
                    if (hkTot > 0 || p.versionMismatch) {
                        SelectObject(hdc, s_FontSmall);
                        SetTextColor(hdc, (badHooks || p.versionMismatch) ? RGB(255, 95, 75) : RGB(120, 210, 150));
                        wchar_t hkBuf[24] = {};
                        if (hkTot > 0) {
                            swprintf_s(hkBuf, p.versionMismatch ? L"⚠%d/%d" : L"%d/%d", hkOk, hkTot);
                        } else {
                            wcscpy_s(hkBuf, L"⚠ver");
                        }
                        RECT rcBadge = { curRight - 36, rcP.top + 2, curRight, rcP.bottom };
                        DrawTextW(hdc, hkBuf, -1, &rcBadge, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                        curRight -= 36;
                    }
                    // Hotkey badge
                    if (g_CaptureHotkeyPluginIdx == i || hasBind) {
                        SelectObject(hdc, s_FontSmall);
                        wchar_t bBuf[28] = {};
                        if (g_CaptureHotkeyPluginIdx == i) {
                            SetTextColor(hdc, RGB(255, 180, 60));
                            wcscpy_s(bBuf, L"[...]");
                        } else {
                            SetTextColor(hdc, RGB(150, 185, 225));
                            wchar_t kn[24] = {};
                            FormatHotkeyName(hkIt->second, kn);
                            swprintf_s(bBuf, L"[%s]", kn);
                        }
                        RECT rcHk = { curRight - 38, rcP.top + 2, curRight, rcP.bottom };
                        DrawTextW(hdc, bBuf, -1, &rcHk, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    }
                }
            }

            // Failed plugins warning section (if any)
            if (!g_PluginMgr.FailedPlugins().empty()) {
                int fy = GetFailedSectionTopY();
                SelectObject(hdc, s_FontSmall);
                SetTextColor(hdc, RGB(255, 105, 85));
                RECT fHdr = { 10, fy, kOvW - 10, fy + 15 };
                DrawTextW(hdc, ruUi ? L"⚠ Ошибки загрузки плагинов:" : L"⚠ Failed plugins:",
                          -1, &fHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                fy += 16;
                for (const auto& fp : g_PluginMgr.FailedPlugins()) {
                    std::wstring lineW = L"• ";
                    if (!fp.id.empty()) {
                        for (char c : fp.id) lineW.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
                    } else {
                        lineW += fp.relPath;
                    }
                    lineW += L": ";
                    for (char c : fp.reason) lineW.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
                    SetTextColor(hdc, RGB(215, 120, 110));
                    RECT fRow = { 12, fy, kOvW - 10, fy + kOvFailRowH };
                    DrawTextW(hdc, lineW.c_str(), -1, &fRow, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    fy += kOvFailRowH;
                }
            }

            // Reload button
            const int reloadIdx = GetOvReloadBtnIdx();
            const RECT rcBtnRel = GetReloadBtnRect();
            SelectObject(hdc, s_Font);
            const bool relSel = mainFocus && (s_Selected == reloadIdx);
            HBRUSH btnBg = CreateSolidBrush(relSel ? RGB(64, 38, 16) : RGB(34, 42, 54));
            FillRect(hdc, &rcBtnRel, btnBg);
            DeleteObject(btnBg);
            HBRUSH btnBr = CreateSolidBrush(relSel ? RGB(255, 160, 50) : RGB(255, 113, 0));
            FrameRect(hdc, &rcBtnRel, btnBr);
            DeleteObject(btnBr);
            SetTextColor(hdc, relSel ? RGB(255, 220, 160) : RGB(240, 244, 248));
            RECT btnTxt = rcBtnRel;
            DrawTextW(hdc, ruUi ? L"Обновить JSON" : L"Reload JSON", -1, &btnTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Counters
            wchar_t cntBuf[64];
            swprintf_s(cntBuf, L"txt: %zu | raw: %zu", g_LocPatches.size(), g_RawPatches.size());
            SetTextColor(hdc, RGB(145, 155, 168));
            RECT rcCnt = { 150, rcBtnRel.top, kOvW - 10, rcBtnRel.bottom };
            DrawTextW(hdc, cntBuf, -1, &rcCnt, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            // Keyboard hint footer
            SelectObject(hdc, s_FontSmall);
            SetTextColor(hdc, RGB(130, 140, 152));
            RECT rcHint = { 10, rcBtnRel.bottom + 8, kOvW - 10, rcBtnRel.bottom + 30 };
            DrawTextW(hdc, ruUi ? L"↑↓ выбор  ←→/Enter настр.  H хоткей  Esc закрыть"
                                : L"↑↓ select  ←→/Enter edit  H hotkey  Esc close",
                      -1, &rcHint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            // ================================================================
            // Side panel (Variant A): plugin options + Hotkey / Reload / Folder
            // ================================================================
            if (hasSide) {
                const auto& sp = g_PluginMgr.Plugins()[static_cast<size_t>(g_SidePluginIdx)];
                RECT vdiv = { kOvW, 1, kOvW + 1, rc.bottom - 1 };
                HBRUSH vdivBr = CreateSolidBrush(RGB(80, 52, 24));
                FillRect(hdc, &vdiv, vdivBr);
                DeleteObject(vdivBr);

                // Side panel header in title bar
                SelectObject(hdc, s_FontBold);
                SetTextColor(hdc, RGB(255, 185, 110));
                const wchar_t* spName = ruUi ? sp.nameRu.c_str() : sp.nameEn.c_str();
                wchar_t spHdr[96] = {};
                swprintf_s(spHdr, L"%s v%hs", spName, sp.version.c_str());
                RECT rcSpHdr = { kOvW + 10, 3, rc.right - 10, 23 };
                DrawTextW(hdc, spHdr, -1, &rcSpHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                const int optCnt = sp.SafeOptionCount();
                for (int oi = 0; oi < optCnt; ++oi) {
                    EdPluginOption opt{};
                    if (!sp.SafeGetOption(oi, &opt)) continue;
                    const RECT rcS = GetSideRowRect(oi, optCnt);
                    const bool sel = g_FocusSide && (g_SideSelected == oi);
                    const wchar_t* oLbl = ruUi
                        ? (opt.labelRu ? opt.labelRu : L"Option")
                        : (opt.labelEn ? opt.labelEn : (opt.labelRu ? opt.labelRu : L"Option"));

                    if (opt.type == ED_OPT_BOOL) {
                        DrawCheckboxRow(hdc, s_Font, rcS, opt.boolValue, opt.dimmed, sel, oLbl);
                    } else if (opt.type == ED_OPT_CHOICE) {
                        if (sel) {
                            RECT hi = { rcS.left - 4, rcS.top, rcS.right + 4, rcS.bottom };
                            HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
                            FillRect(hdc, &hi, hiBg);
                            DeleteObject(hiBg);
                            RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
                            HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
                            FillRect(hdc, &bar, barBr);
                            DeleteObject(barBr);
                        }
                        SelectObject(hdc, s_Font);
                        SetTextColor(hdc, opt.dimmed ? RGB(120, 126, 136) : (sel ? RGB(255, 200, 130) : RGB(226, 232, 240)));
                        RECT rL = { rcS.left + 4, rcS.top, rcS.right - 88, rcS.bottom };
                        DrawTextW(hdc, oLbl, -1, &rL, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        const wchar_t* vStr = ruUi
                            ? (opt.valueRu ? opt.valueRu : L"-")
                            : (opt.valueEn ? opt.valueEn : (opt.valueRu ? opt.valueRu : L"-"));
                        wchar_t vFmt[64] = {};
                        swprintf_s(vFmt, L"‹ %s ›", vStr);
                        SetTextColor(hdc, opt.dimmed ? RGB(120, 126, 136) : RGB(255, 150, 50));
                        RECT rV = { rcS.right - 88, rcS.top, rcS.right, rcS.bottom };
                        DrawTextW(hdc, vFmt, -1, &rV, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    } else if (opt.type == ED_OPT_TEXT) {
                        if (sel) {
                            RECT hi = { rcS.left - 4, rcS.top, rcS.right + 4, rcS.bottom };
                            HBRUSH hiBg = CreateSolidBrush(RGB(46, 28, 12));
                            FillRect(hdc, &hi, hiBg);
                            DeleteObject(hiBg);
                            RECT bar = { hi.left, hi.top, hi.left + 3, hi.bottom };
                            HBRUSH barBr = CreateSolidBrush(RGB(255, 113, 0));
                            FillRect(hdc, &bar, barBr);
                            DeleteObject(barBr);
                        }
                        SelectObject(hdc, s_Font);
                        SetTextColor(hdc, opt.dimmed ? RGB(120, 126, 136) : (sel ? RGB(255, 200, 130) : RGB(210, 218, 226)));
                        RECT rL = { rcS.left + 4, rcS.top, rcS.left + 108, rcS.bottom };
                        DrawTextW(hdc, oLbl, -1, &rL, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        const wchar_t* vStr = ruUi
                            ? (opt.valueRu && opt.valueRu[0] ? opt.valueRu : L"(авто)")
                            : (opt.valueEn && opt.valueEn[0] ? opt.valueEn : (opt.valueRu && opt.valueRu[0] ? opt.valueRu : L"(auto)"));
                        SetTextColor(hdc, opt.dimmed ? RGB(110, 116, 126) : RGB(145, 195, 235));
                        RECT rV = { rcS.left + 112, rcS.top, rcS.right, rcS.bottom };
                        DrawTextW(hdc, vStr, -1, &rV, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    } else {
                        // ED_OPT_ACTION button
                        SelectObject(hdc, s_Font);
                        HBRUSH aBg = CreateSolidBrush(sel ? RGB(64, 38, 16) : RGB(28, 34, 44));
                        FillRect(hdc, &rcS, aBg);
                        DeleteObject(aBg);
                        HBRUSH aBr = CreateSolidBrush(sel ? RGB(255, 160, 50) : RGB(90, 68, 46));
                        FrameRect(hdc, &rcS, aBr);
                        DeleteObject(aBr);
                        SetTextColor(hdc, opt.dimmed ? RGB(120, 126, 136) : (sel ? RGB(255, 220, 160) : RGB(230, 236, 242)));
                        RECT rA = rcS;
                        DrawTextW(hdc, oLbl, -1, &rA, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    }
                }

                // Divider above built-in plugin actions
                if (optCnt > 0) {
                    const RECT rcAct0 = GetSideRowRect(optCnt, optCnt);
                    RECT sdiv = { kOvW + 10, rcAct0.top - 5, rc.right - 10, rcAct0.top - 4 };
                    HBRUSH sdivBr = CreateSolidBrush(RGB(56, 44, 32));
                    FillRect(hdc, &sdiv, sdivBr);
                    DeleteObject(sdivBr);
                }

                // Built-in side panel actions: [Hotkey], [Reload], [Open folder]
                wchar_t hkActLbl[80] = {};
                if (g_CaptureHotkeyPluginIdx == g_SidePluginIdx) {
                    wcscpy_s(hkActLbl, ruUi ? L"Нажмите клавишу (Esc=сброс)..." : L"Press key (Esc=clear)...");
                } else {
                    auto hkIt = g_PluginHotkeys.find(sp.id);
                    if (hkIt != g_PluginHotkeys.end() && hkIt->second >= 8) {
                        wchar_t kn[24] = {};
                        FormatHotkeyName(hkIt->second, kn);
                        swprintf_s(hkActLbl, ruUi ? L"Хоткей: [%s]" : L"Hotkey: [%s]", kn);
                    } else {
                        wcscpy_s(hkActLbl, ruUi ? L"Хоткей: [нет]" : L"Hotkey: [none]");
                    }
                }
                const wchar_t* builtInLabels[3] = {
                    hkActLbl,
                    ruUi ? L"↻ Перезагрузить DLL [R]" : L"↻ Reload DLL [R]",
                    ruUi ? L"📁 Открыть папку [O]"   : L"📁 Open folder [O]",
                };
                for (int bi = 0; bi < 3; ++bi) {
                    const int si = optCnt + bi;
                    const RECT rcB = GetSideRowRect(si, optCnt);
                    const bool sel = g_FocusSide && (g_SideSelected == si);
                    SelectObject(hdc, s_Font);
                    HBRUSH bBg = CreateSolidBrush(sel ? RGB(64, 38, 16) : RGB(26, 32, 42));
                    FillRect(hdc, &rcB, bBg);
                    DeleteObject(bBg);
                    HBRUSH bBr = CreateSolidBrush(sel ? RGB(255, 160, 50) : RGB(75, 58, 40));
                    FrameRect(hdc, &rcB, bBr);
                    DeleteObject(bBr);
                    SetTextColor(hdc, sel ? RGB(255, 220, 160) : RGB(215, 224, 234));
                    RECT rT = rcB;
                    DrawTextW(hdc, builtInLabels[bi], -1, &rT, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
            }

            if (cw > 0 && ch > 0) {
                BitBlt(screenDc, 0, 0, cw, ch, hdc, 0, 0, SRCCOPY);
            }
            SelectObject(hdc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY: {
            KillTimer(hwnd, 1);
            if (g_ToastHwnd) {
                DestroyWindow(g_ToastHwnd);
                g_ToastHwnd = nullptr;
            }
            if (s_Font) DeleteObject(s_Font);
            if (s_FontBold) DeleteObject(s_FontBold);
            if (s_FontSmall) DeleteObject(s_FontSmall);
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static DWORD WINAPI OverlayThreadProc(LPVOID) {
    Sleep(2500); // Wait for EliteDangerous64.exe main window to initialize
    RefreshAvailableFiles();
    DiscoverAndLoadPluginsOnce();
    ClampOverlayToMonitor(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = OverlayWndProc;
    wc.hInstance     = g_SelfModule;
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"EDRuFixOverlayClass";
    RegisterClassExW(&wc);

    WNDCLASSEXW twc{};
    twc.cbSize        = sizeof(twc);
    twc.lpfnWndProc   = ToastWndProc;
    twc.hInstance     = g_SelfModule;
    twc.lpszClassName = L"EDRuFixToastClass";
    RegisterClassExW(&twc);

    g_ToastHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        twc.lpszClassName, L"", WS_POPUP,
        0, 0, 290, 32, nullptr, nullptr, g_SelfModule, nullptr);
    if (g_ToastHwnd) {
        SetLayeredWindowAttributes(g_ToastHwnd, 0, 230, LWA_ALPHA);
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        wc.lpszClassName,
        L"ED RU FIX",
        WS_POPUP,
        g_OverlayX, g_OverlayY, GetOverlayWidth(), GetOverlayHeight(),
        nullptr, nullptr, g_SelfModule, nullptr);
    if (!hwnd) return 0;

    g_OverlayHwnd = hwnd;
    SetLayeredWindowAttributes(hwnd, 0, 232, LWA_ALPHA);
    // Visibility is managed by WM_TIMER (shows only when Elite Dangerous is the active window)

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_OverlayHwnd = nullptr;
    return 0;
}

// ============================================================================
// Initialization
// ============================================================================
static bool IsEliteDangerousProcess() {
    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return false;
    const wchar_t* name = wcsrchr(exePath, L'\\');
    name = name ? (name + 1) : exePath;
    return _wcsicmp(name, L"EliteDangerous64.exe") == 0;
}

static LONG CALLBACK CrashVehHandler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_PRIV_INSTRUCTION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    static volatile LONG s_Logged = 0;
    if (InterlockedCompareExchange(&s_Logged, 1, 0) != 0) return EXCEPTION_CONTINUE_SEARCH;

    uint64_t rip = ep->ContextRecord->Rip;
    HMODULE mod = nullptr;
    char modName[MAX_PATH] = "<unknown>";
    uint64_t rva = 0;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(rip), &mod) && mod) {
        GetModuleFileNameA(mod, modName, MAX_PATH);
        const char* slash = strrchr(modName, '\\');
        if (slash) memmove(modName, slash + 1, strlen(slash + 1) + 1);
        rva = rip - reinterpret_cast<uint64_t>(mod);
    }
    LogMsg("[CRASH] code=0x%08X rip=%p (%s+0x%llX) av_rw=%llu av_addr=%p rcx=%p rdx=%p r8=%p r9=%p rax=%p",
           code, reinterpret_cast<void*>(rip), modName, static_cast<unsigned long long>(rva),
           static_cast<unsigned long long>(ep->ExceptionRecord->ExceptionInformation[0]),
           reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]),
           reinterpret_cast<void*>(ep->ContextRecord->Rcx),
           reinterpret_cast<void*>(ep->ContextRecord->Rdx),
           reinterpret_cast<void*>(ep->ContextRecord->R8),
           reinterpret_cast<void*>(ep->ContextRecord->R9),
           reinterpret_cast<void*>(ep->ContextRecord->Rax));

    void* frames[16] = {};
    USHORT nFrames = CaptureStackBackTrace(0, 16, frames, nullptr);
    for (USHORT i = 0; i < nFrames; ++i) {
        HMODULE fm = nullptr;
        char fName[MAX_PATH] = "<unknown>";
        uint64_t fRva = 0;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(frames[i]), &fm) && fm) {
            GetModuleFileNameA(fm, fName, MAX_PATH);
            const char* sl = strrchr(fName, '\\');
            if (sl) memmove(fName, sl + 1, strlen(sl + 1) + 1);
            fRva = reinterpret_cast<uint64_t>(frames[i]) - reinterpret_cast<uint64_t>(fm);
        }
        LogMsg("[CRASH]   #%02u %p (%s+0x%llX)", i, frames[i], fName, static_cast<unsigned long long>(fRva));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void GetExeFileVersionString(HMODULE exeMod, char outBuf[64]) {
    strcpy_s(outBuf, 64, "unknown");
    if (!exeMod) return;
    HRSRC hr = FindResourceW(exeMod, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16)); // RT_VERSION = 16
    if (!hr) return;
    DWORD sz = SizeofResource(exeMod, hr);
    HGLOBAL hg = LoadResource(exeMod, hr);
    if (!hg || sz < 64) return;
    const uint8_t* p = static_cast<const uint8_t*>(LockResource(hg));
    if (!p) return;
    // Scan for VS_FIXEDFILEINFO signature 0xFEEF04BD (4-byte aligned)
    for (DWORD off = 0; off + 52 <= sz; off += 4) {
        uint32_t sig = 0;
        memcpy(&sig, p + off, 4);
        if (sig == 0xFEEF04BDU) {
            uint32_t ms = 0, ls = 0;
            memcpy(&ms, p + off + 8, 4);
            memcpy(&ls, p + off + 12, 4);
            snprintf(outBuf, 64, "%u.%u.%u.%u",
                     (ms >> 16) & 0xFFFF, ms & 0xFFFF,
                     (ls >> 16) & 0xFFFF, ls & 0xFFFF);
            return;
        }
    }
}

static void LogColocatedProxyDlls() {
    static const wchar_t* const kKnownProxies[] = {
        L"d3d11.dll", L"dxgi.dll", L"d3d10.dll", L"d3d9.dll",
        L"xinput9_1_0.dll", L"version.dll", L"winmm.dll", L"opengl32.dll",
        L"ReShade64.dll"
    };
    std::string found;
    for (const wchar_t* name : kKnownProxies) {
        if (SiblingFileExists(name)) {
            if (!found.empty()) found += ", ";
            for (const wchar_t* p = name; *p; ++p) {
                found.push_back(static_cast<char>(*p));
            }
        }
    }
    LogMsg("[init] Co-located proxy DLLs: %s", found.empty() ? "none" : found.c_str());
}

static void InstallHooks() {
    if (!IsEliteDangerousProcess()) return;
    RotateLogFile();
    AddVectoredExceptionHandler(1, CrashVehHandler);

    HMODULE exeMod = GetModuleHandleW(nullptr);
    GetExeFileVersionString(exeMod, g_ExeVersionStr);
    LogMsg("[init] ED RU FIX v%s (git=%s, built=%s %s) | target=%s | exe=%s",
           ED_FIX_VER_STR, ED_FIX_GIT_HASH, __DATE__, __TIME__, ED_FIX_GAME_VER, g_ExeVersionStr);
    LogColocatedProxyDlls();

    g_TrackedEntries.reserve(4096);
    LoadOverlayConfig();
    g_FontFixActive = (g_CfgDisableFontFix == 0);
    LoadCustomFontGfx();

    if (!exeMod) return;
    TextSection ts = GetTextSection(exeMod);
    if (!ts.start) return;

    LONG hooksOk = 0;

    // 1. Install Cyrillic font hook (RegisterScaleformLanguageData)
    static const int16_t kFontPat[] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20,
        0x33, 0xf6, 0x48, 0x8b, 0xf9, 0x8b, 0xde, 0x39, 0x59, 0x08, 0x76, 0x1f,
        0xe8, -1, -1, -1, -1,
        0x48, 0x8b, 0x17, 0x48, 0x8b, 0xc8, 0x48, 0x8b, 0x14, 0xda,
        0xe8, -1, -1, -1, -1,
        0x8b, 0x47, 0x08, 0x48, 0xff, 0xc3, 0x48, 0x3b, 0xd8, 0x72, 0xe1,
        0x39, 0x77, 0x18
    };
    if (uint8_t* addr = FindPattern(ts, kFontPat, sizeof(kFontPat) / sizeof(kFontPat[0]))) {
        if (g_FontDetour.Install(addr, reinterpret_cast<void*>(&Hook_RegisterScaleformLanguageData))) {
            g_OrigRegister = reinterpret_cast<RegisterFn>(g_FontDetour.trampoline);
            ++hooksOk;
            LogMsg("[font] Hook installed at %p", addr);
        }
    } else {
        LogMsg("[font] Pattern not found; font hook skipped.");
    }

    // 2. Install universal Scaleform font redirect (GFx::FontManager::CreateFontHandle)
    static const int16_t kCreateFontPat[] = {
        0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x48, 0x20, 0x44, 0x89, 0x40, 0x18, 0x48, 0x89, 0x48, 0x08,
        0x55, 0x53, 0x41, 0x56, 0x48, 0x8d, 0x6c, 0x24, 0x80, 0x48, 0x81, 0xec, 0x80, 0x01, 0x00, 0x00,
        0x48, 0x89, 0x70, 0xe0, 0x45, 0x33, 0xf6, 0x48, 0x89, 0x78, 0xd8, 0x41, 0x8b, 0xf0,
        0x4c, 0x89, 0x60, 0xd0, 0x41, 0x8b, 0xfe, 0x4c, 0x89, 0x68, 0xc8
    };
    if (uint8_t* addr = FindPattern(ts, kCreateFontPat, sizeof(kCreateFontPat) / sizeof(kCreateFontPat[0]))) {
        if (g_CreateFontDetour.Install(addr, reinterpret_cast<void*>(&Hook_CreateFontHandle))) {
            g_OrigCreateFontHandle = reinterpret_cast<CreateFontHandleFn>(g_CreateFontDetour.trampoline);
            ++hooksOk;
            LogMsg("[fontmgr] Hook installed at %p", addr);
        }
    } else {
        LogMsg("[fontmgr] CreateFontHandle pattern not found; fontmgr hook skipped.");
    }

    // 2b. Install AddFontDataResource hook (swaps embedded DefineFont2/3 in .gfx movies)
    static const int16_t kAddFontDataPat[] = {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20,
        0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30,
        0x48, 0x8b, 0x05, -1, -1, -1, -1,
        0x4c, 0x8d, 0x3d, -1, -1, -1, -1,
        0x48, 0x8b, 0xea, 0x48, 0x8b, 0xf9, 0x49, 0x8b, 0xd1, 0x49, 0x8b, 0xcf, 0x49, 0x8b, 0xf1,
        0x4d, 0x8b, 0xf0, 0xff, 0x50, 0x08, 0x41, 0x8b, 0x06
    };
    if (uint8_t* addr = FindPattern(ts, kAddFontDataPat, sizeof(kAddFontDataPat) / sizeof(kAddFontDataPat[0]))) {
        if (g_AddFontDataDetour.Install(addr, reinterpret_cast<void*>(&Hook_AddFontDataResource))) {
            g_OrigAddFontData = reinterpret_cast<AddFontDataResourceFn>(g_AddFontDataDetour.trampoline);
            ++hooksOk;
            LogMsg("[fontdata] Hook installed at %p", addr);
        }
    } else {
        LogMsg("[fontdata] AddFontDataResource pattern not found; fontdata hook skipped.");
    }

    // 3. Load ed_loc_patch.json (if present) and install OverlayResourceDomain::Find hook
    //    (handles both FGDK:Text:txt patches and DefaultExtendedCharacterSet:kerning)
    LoadLocPatchJson();
    {
        static const int16_t kFindPat[] = {
            0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8d, 0x6c, 0x24, 0x20,
            0x48, 0x89, 0x5d, 0x30, 0x48, 0x89, 0x75, 0x38, 0x48, 0x89, 0x7d, 0x40,
            0x48, 0x8b, 0x05, -1, -1, -1, -1,
            0x48, 0x33, 0xc5, 0x48, 0x89, 0x45, 0x00, 0x4c, 0x8b, 0x0a,
            0x48, 0x8d, 0x3d, -1, -1, -1, -1,
            0x33, 0xdb, 0x45, 0x8b, 0xf8, 0x48, 0x8b, 0xf2, 0x4c, 0x8b, 0xf1
        };
        if (uint8_t* addr = FindPattern(ts, kFindPat, sizeof(kFindPat) / sizeof(kFindPat[0]))) {
            if (g_LocDetour.Install(addr, reinterpret_cast<void*>(&Hook_OverlayResourceDomainFind))) {
                g_OrigFind = reinterpret_cast<FindResourceFn>(g_LocDetour.trampoline);
                ++hooksOk;
                LogMsg("[loc] Hook installed at %p (%zu txt patches active)", addr, g_LocPatches.size());
            }
        } else {
            LogMsg("[loc] OverlayResourceDomain::Find pattern not found; loc/kerning hook skipped.");
        }
    }

    // 4. Load ed_raw_patch.json (if present) and install Scaleform TextField setter hooks
    LoadRawPatchJson();
    {
        uint8_t* textSetAddr = nullptr;
        uint8_t* htmlSetAddr = nullptr;
        FindTextFieldSettersInRdata(exeMod, textSetAddr, htmlSetAddr);
        // Both thunks start with: 48 83 EC 48 48 8B 4C 24 78 4D 8B 50 10 48 89 54 24 20 (18 bytes)
        if (textSetAddr && textSetAddr[0] == 0x48 && textSetAddr[1] == 0x83 && textSetAddr[2] == 0xEC) {
            if (g_TextSetDetour.Install(textSetAddr, reinterpret_cast<void*>(&Hook_TextSet), 18)) {
                g_OrigTextSet = reinterpret_cast<TextFieldSetterFn>(g_TextSetDetour.trampoline);
                ++hooksOk;
                LogMsg("[raw] TextField::textSet hook installed at %p", textSetAddr);
            }
        }
        if (htmlSetAddr && htmlSetAddr[0] == 0x48 && htmlSetAddr[1] == 0x83 && htmlSetAddr[2] == 0xEC) {
            if (g_HtmlTextSetDetour.Install(htmlSetAddr, reinterpret_cast<void*>(&Hook_HtmlTextSet), 18)) {
                g_OrigHtmlTextSet = reinterpret_cast<TextFieldSetterFn>(g_HtmlTextSetDetour.trampoline);
                ++hooksOk;
                LogMsg("[raw] TextField::htmlTextSet hook installed at %p", htmlSetAddr);
            }
        }
    }

    // 5. Locate 3D TextMesh char->cell and UTF-8->byte tables & hook D3D11CreateDevice IAT
    {
        static const int16_t kCellTblPat[] = {
            0x49, 0x89, 0x5b, 0x08,
            0x48, 0x8d, 0x15, -1, -1, -1, -1,
            0x49, 0x89, 0x6b, 0x10, 0x49
        };
        if (uint8_t* addr = FindPattern(ts, kCellTblPat, sizeof(kCellTblPat) / sizeof(kCellTblPat[0]))) {
            int32_t disp = 0;
            memcpy(&disp, addr + 7, 4);
            g_CharToCellTable = (addr + 11) + disp;
        }

        static const int16_t kUtf8TblPat[] = {
            0x4c, 0x89, 0x64, 0x24, 0x30,
            0x4c, 0x8d, 0x0d, -1, -1, -1, -1,
            0x4c, 0x89, 0x74, 0x24, 0x28,
            0x41, 0xbc, 0xff, 0xff, 0xff, 0xff
        };
        if (uint8_t* addr = FindPattern(ts, kUtf8TblPat, sizeof(kUtf8TblPat) / sizeof(kUtf8TblPat[0]))) {
            int32_t disp = 0;
            memcpy(&disp, addr + 8, 4);
            g_Utf8ToByteTable = reinterpret_cast<TextMeshUtf8Entry*>((addr + 12) + disp);
        }

        if (g_CharToCellTable && g_Utf8ToByteTable) {
            ++hooksOk;
            LogMsg("[textmesh] Located char->cell=%p, utf8->byte=%p",
                   g_CharToCellTable, g_Utf8ToByteTable);
        } else {
            LogMsg("[textmesh] Warning: TextMesh tables not found (cell=%p, utf8=%p)",
                   g_CharToCellTable, g_Utf8ToByteTable);
        }

        void* origD3D11 = nullptr;
        if (HookExeIatEntry(exeMod, "d3d11.dll", "D3D11CreateDevice",
                            reinterpret_cast<void*>(&Hook_D3D11CreateDevice), &origD3D11)) {
            g_OrigD3D11CreateDevice = reinterpret_cast<D3D11CreateDeviceFn>(origD3D11);
            ++hooksOk;
            LogMsg("[textmesh] Hooked d3d11.dll!D3D11CreateDevice IAT (orig=%p)", origD3D11);
        } else {
            LogMsg("[textmesh] Warning: D3D11CreateDevice IAT entry not found.");
        }

        // 5b. Hook TextMesh UTF-8 encoder (0x142881240) for hardcoded English 3D strings
        {
            static const int16_t kEncodePat[] = {
                0x40, 0x53, 0x56, 0x41, 0x55, 0x48, 0x83, 0xec, 0x40, 0x45, 0x33, 0xed,
                0x48, 0x8b, 0xd9, 0x4c, 0x89, 0x29, 0x48, 0x8b, 0xf2, 0x48, 0x8b, 0x0a
            };
            if (uint8_t* addr = FindPattern(ts, kEncodePat, sizeof(kEncodePat) / sizeof(kEncodePat[0]))) {
                if (g_TextMeshEncodeDetour.Install(addr, reinterpret_cast<void*>(&Hook_TextMeshEncode), 15)) {
                    g_OrigTextMeshEncode = reinterpret_cast<TextMeshEncodeFn>(g_TextMeshEncodeDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[textmesh] TextMesh UTF-8 encoder hook installed at %p", addr);
                }
            }
        }

        // 6. Hook ComputeUiFovOffsetMatrix (0x1445e74d0) + per-panel flat exclusion (MainMenu)
        {
            static const int16_t kUiFovPat[] = {
                0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40,
                0x0f, 0x28, 0x05, -1, -1, -1, -1,
                0x48, 0x8b, 0xf1, 0xf3, 0x0f, 0x59, 0x02, 0x48, 0x8d, 0x4c
            };
            if (uint8_t* addr = FindPattern(ts, kUiFovPat, sizeof(kUiFovPat) / sizeof(kUiFovPat[0]))) {
                if (g_FovDetour.Install(addr, reinterpret_cast<void*>(&Hook_UiFovOffsetMatrix), 15)) {
                    g_OrigUiFovOffset = reinterpret_cast<UiFovOffsetMatrixFn>(g_FovDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[ui-fov] ComputeUiFovOffsetMatrix hook installed at %p", addr);
                }
            } else {
                LogMsg("[ui-fov] ComputeUiFovOffsetMatrix pattern not found.");
            }

            static const int16_t kUiPanelInitPat[] = {
                0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18,
                0x48, 0x89, 0x7c, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xec, 0x70,
                0x48, 0x8d, 0x05, -1, -1, -1, -1,
                0xc6, 0x41, 0x08, 0x00, 0x48, 0x89, 0x01, 0x48, 0x8b, 0xea,
                0x48, 0x8d, 0x05, -1, -1, -1, -1,
                0x48, 0x8b, 0xf9, 0x48, 0x89, 0x41, 0x10,
                0x48, 0x8d, 0x15, -1, -1, -1, -1
            };
            if (uint8_t* addr = FindPattern(ts, kUiPanelInitPat, sizeof(kUiPanelInitPat) / sizeof(kUiPanelInitPat[0]))) {
                if (g_UiPanelInitDetour.Install(addr, reinterpret_cast<void*>(&Hook_UiPanelInitSurface), 15)) {
                    g_OrigUiPanelInit = reinterpret_cast<UiPanelInitSurfaceFn>(g_UiPanelInitDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[ui-fov] UiPanelInitSurface hook installed at %p", addr);
                }
            }

            static const int16_t kUiPanelPostInitPat[] = {
                0x48, 0x89, 0x5c, 0x24, 0x20, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57,
                0x48, 0x83, 0xec, 0x20,
                0xc6, 0x81, 0xd1, 0x07, 0x00, 0x00, 0x00,
                0x4c, 0x8b, 0xe9, 0x48, 0x8b, 0x49, 0x28, 0x48
            };
            if (uint8_t* addr = FindPattern(ts, kUiPanelPostInitPat, sizeof(kUiPanelPostInitPat) / sizeof(kUiPanelPostInitPat[0]))) {
                if (g_UiPanelPostInitDetour.Install(addr, reinterpret_cast<void*>(&Hook_UiPanelPostInit), 17)) {
                    g_OrigUiPanelPostInit = reinterpret_cast<UiPanelPostInitFn>(g_UiPanelPostInitDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[ui-fov] UiPanelPostInit hook installed at %p", addr);
                }
            }
        }

        // 7. Hook LookupEngineerField (0x140e799a0) to fix Russian "Алиот" -> "Alioth"
        {
            static const int16_t kEngFieldPat[] = {
                0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20,
                0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30,
                0x0f, 0xb6, 0x02, 0x48, 0x8b, 0xfa, 0x48, 0xff, 0xc2, 0x4c, 0x8b, 0xf9,
                0x41, 0xb8, 0x05, 0x15, 0x00, 0x00, 0x84, 0xc0
            };
            if (uint8_t* addr = FindPattern(ts, kEngFieldPat, sizeof(kEngFieldPat) / sizeof(kEngFieldPat[0]))) {
                if (g_EngFieldDetour.Install(addr, reinterpret_cast<void*>(&Hook_LookupEngineerField), 15)) {
                    g_OrigLookupEngField = reinterpret_cast<LookupEngineerFieldFn>(g_EngFieldDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[engineer] LookupEngineerField hook installed at %p", addr);
                }
            }
        }

        // 8. Hook GetKeyNamesForLayout (0x1405cae20) for layout-independent EN keybind hints
        {
            static const int16_t kKeyNamesPat[] = {
                0x40, 0x55, 0x53, 0x56, 0x57,
                0x48, 0x8D, 0xAC, 0x24, 0x58, 0xFE, 0xFF, 0xFF,
                0x48, 0x81, 0xEC, 0xA8, 0x02, 0x00, 0x00,
                0x48, 0x8B, 0x05, -1, -1, -1, -1,
                0x48, 0x33, 0xC4
            };
            if (uint8_t* addr = FindPattern(ts, kKeyNamesPat, sizeof(kKeyNamesPat) / sizeof(kKeyNamesPat[0]))) {
                if (g_KeyNamesDetour.Install(addr, reinterpret_cast<void*>(&Hook_GetKeyNamesForLayout), 20)) {
                    g_OrigGetKeyNamesForLayout = reinterpret_cast<GetKeyNamesForLayoutFn>(g_KeyNamesDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[keyhints] GetKeyNamesForLayout hook installed at %p", addr);
                }
            }
        }

        // 9. Hook GFx::Text::StyledText::ParseHtml (wchar_t*, 0x14033e130 / 0x14033f750)
        // Covers both UTF-8 and UTF-16 ParseHtml callers (including DefineEditText via GFx::Translator)
        {
            static const int16_t kParseHtmlWPat[] = {
                0x4C, 0x89, 0x4C, 0x24, 0x20,
                0x48, 0x89, 0x4C, 0x24, 0x08,
                0x55, 0x53, 0x57, 0x41, 0x55,
                0x48, 0x8D, 0xAC, 0x24, 0x68, 0xFD, 0xFF, 0xFF,
                0x48, 0x81, 0xEC, 0x98, 0x03, 0x00, 0x00,
                0x49, 0x8B, 0xF8, 0x48, 0x8B, 0xDA, 0x4C, 0x8B, 0xE9
            };
            if (uint8_t* addr = FindPattern(ts, kParseHtmlWPat, sizeof(kParseHtmlWPat) / sizeof(kParseHtmlWPat[0]))) {
                if (g_ParseHtmlDetour.Install(addr, reinterpret_cast<void*>(&Hook_ParseHtmlW), 15)) {
                    g_OrigParseHtmlW = reinterpret_cast<ParseHtmlWFn>(g_ParseHtmlDetour.trampoline);
                    ++hooksOk;
                    LogMsg("[raw] StyledText::ParseHtml(wchar_t*) hook installed at %p", addr);
                }
            }
        }
    }

    InterlockedExchange(&g_HooksInstalled, hooksOk);
    LogMsg("[init] Hooks installed: %ld/%ld", hooksOk, kHooksTotal);
}

// ============================================================================
// Lazy passthrough to real C:\Windows\System32\dinput8.dll
// ============================================================================
using FnDirectInput8Create  = HRESULT(WINAPI*)(HINSTANCE, DWORD, const void*, void**, void*);
using FnDllCanUnloadNow     = HRESULT(WINAPI*)();
using FnDllGetClassObject   = HRESULT(WINAPI*)(const void*, const void*, void**);
using FnDllRegisterServer   = HRESULT(WINAPI*)();
using FnDllUnregisterServer = HRESULT(WINAPI*)();
using FnGetdfDIJoystick     = const void*(WINAPI*)();

static INIT_ONCE g_RealInitOnce = INIT_ONCE_STATIC_INIT;
static HMODULE   g_RealDInput8  = nullptr;
static FnDirectInput8Create  pDirectInput8Create  = nullptr;
static FnDllCanUnloadNow     pDllCanUnloadNow     = nullptr;
static FnDllGetClassObject   pDllGetClassObject   = nullptr;
static FnDllRegisterServer   pDllRegisterServer   = nullptr;
static FnDllUnregisterServer pDllUnregisterServer = nullptr;
static FnGetdfDIJoystick     pGetdfDIJoystick     = nullptr;

static BOOL CALLBACK LoadRealDInput8(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sysDir[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 20) {
        wcscat_s(sysDir, L"\\dinput8.dll");
        g_RealDInput8 = LoadLibraryW(sysDir);
        if (g_RealDInput8) {
            pDirectInput8Create = reinterpret_cast<FnDirectInput8Create>(
                GetProcAddress(g_RealDInput8, "DirectInput8Create"));
            pDllCanUnloadNow = reinterpret_cast<FnDllCanUnloadNow>(
                GetProcAddress(g_RealDInput8, "DllCanUnloadNow"));
            pDllGetClassObject = reinterpret_cast<FnDllGetClassObject>(
                GetProcAddress(g_RealDInput8, "DllGetClassObject"));
            pDllRegisterServer = reinterpret_cast<FnDllRegisterServer>(
                GetProcAddress(g_RealDInput8, "DllRegisterServer"));
            pDllUnregisterServer = reinterpret_cast<FnDllUnregisterServer>(
                GetProcAddress(g_RealDInput8, "DllUnregisterServer"));
            pGetdfDIJoystick = reinterpret_cast<FnGetdfDIJoystick>(
                GetProcAddress(g_RealDInput8, "GetdfDIJoystick"));
        }
    }
    return TRUE;
}

static void EnsureRealDInput8() {
    InitOnceExecuteOnce(&g_RealInitOnce, LoadRealDInput8, nullptr, nullptr);
}

extern "C" {

HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, const void* riidltf, void** ppvOut, void* punkOuter) {
    EnsureRealDInput8();
    return pDirectInput8Create ? pDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter) : E_FAIL;
}

HRESULT WINAPI Proxy_DllCanUnloadNow() {
    EnsureRealDInput8();
    return pDllCanUnloadNow ? pDllCanUnloadNow() : S_FALSE;
}

HRESULT WINAPI Proxy_DllGetClassObject(const void* rclsid, const void* riid, void** ppv) {
    EnsureRealDInput8();
    return pDllGetClassObject ? pDllGetClassObject(rclsid, riid, ppv) : E_FAIL;
}

HRESULT WINAPI Proxy_DllRegisterServer() {
    EnsureRealDInput8();
    return pDllRegisterServer ? pDllRegisterServer() : E_FAIL;
}

HRESULT WINAPI Proxy_DllUnregisterServer() {
    EnsureRealDInput8();
    return pDllUnregisterServer ? pDllUnregisterServer() : E_FAIL;
}

const void* WINAPI Proxy_GetdfDIJoystick() {
    EnsureRealDInput8();
    return pGetdfDIJoystick ? pGetdfDIJoystick() : nullptr;
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_SelfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InstallHooks();
        if (IsEliteDangerousProcess()) {
            g_OverlayThread = CreateThread(nullptr, 0, OverlayThreadProc, nullptr, 0, nullptr);
        }
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        // When lpvReserved != nullptr, the process is terminating: OS already stops
        // threads and reclaims memory, so avoid PostMessageW / VirtualProtect here.
        if (lpvReserved != nullptr) return TRUE;

        g_PluginMgr.ShutdownAll();
        if (g_OverlayHwnd) PostMessageW(g_OverlayHwnd, WM_CLOSE, 0, 0);
        if (g_OverlayThread) {
            WaitForSingleObject(g_OverlayThread, 1000);
            CloseHandle(g_OverlayThread);
            g_OverlayThread = nullptr;
        }
        g_FontDetour.Restore();
        g_CreateFontDetour.Restore();
        g_AddFontDataDetour.Restore();
        g_LocDetour.Restore();
        g_TextSetDetour.Restore();
        g_HtmlTextSetDetour.Restore();
        g_TextMeshEncodeDetour.Restore();
        g_FovDetour.Restore();
        g_UiPanelInitDetour.Restore();
        g_UiPanelPostInitDetour.Restore();
        g_EngFieldDetour.Restore();
        g_KeyNamesDetour.Restore();
        g_ParseHtmlDetour.Restore();
    }
    return TRUE;
}
