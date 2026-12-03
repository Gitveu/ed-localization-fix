#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstddef>
#include <cstdint>

// ============================================================================
// ED RU FIX Plugin Manager C-ABI v2 (with backward-compatible extensions)
//
// DINPUT8.dll discovers and loads any DLL exporting EdPlugin_QueryInfo +
// EdPlugin_Init + EdPlugin_Shutdown + EdPlugin_SetEnabled strictly from:
//   1. plugins\<folder>\*.dll  (recommended: isolated per-plugin folder)
//   2. plugins\*.dll           (direct drop-in DLL)
//
// Optional exports (discovered via GetProcAddress, safe to omit):
//   - EdPlugin_GetHooksInstalled / EdPlugin_GetHooksTotal
//   - EdPlugin_GetOptionCount / EdPlugin_GetOption / EdPlugin_StepOption
//   - EdPlugin_OnOverlayToggled
//   - EdPlugin_GetTargetGameVersion
// ============================================================================
static constexpr uint32_t ED_PLUGIN_API_VERSION = 2;

struct EdPluginHostApi {
    // --- Core v2 prefix (fixed layout, never reorder) ---
    uint32_t apiVersion;
    void (*LogLine)(const char* msg);
    bool (*IsOverlayRussian)();
    bool (*IsOverlayOpen)();

    // --- Backward-compatible v2.1+ extensions (check structSize before use) ---
    uint32_t    structSize;
    const char* (*GetGameVersion)();
    uint8_t*    (*FindPattern)(const int16_t* pat, size_t patLen);
    void        (*ShowToast)(const wchar_t* msg);
    bool        (*GetGameTextSection)(uint8_t** outStart, size_t* outSize);
};

struct EdPluginInfo {
    uint32_t       apiVersion;     // must equal ED_PLUGIN_API_VERSION
    const char*    id;             // stable ASCII key for INI (e.g. "my_plugin")
    const wchar_t* nameRu;         // Russian display label in F6 menu
    const wchar_t* nameEn;         // English display label in F6 menu
    const char*    version;        // plugin version string (e.g. "1.1.0")
    bool           defaultEnabled; // initial enabled state when absent from INI
};

enum EdPluginOptionType : uint32_t {
    ED_OPT_BOOL   = 0, // Checkbox row
    ED_OPT_CHOICE = 1, // Value stepper (< value >) controlled by Left/Right or click
    ED_OPT_ACTION = 2, // Action button triggered by Enter/Space or click
    ED_OPT_TEXT   = 3, // UTF-16 text field (current value in valueRu/valueEn, edited via EdPlugin_SetOptionText)
};

struct EdPluginOption {
    EdPluginOptionType type;      // ED_OPT_BOOL / ED_OPT_CHOICE / ED_OPT_ACTION
    const wchar_t*     labelRu;   // Russian label
    const wchar_t*     labelEn;   // English label (falls back to labelRu if null)
    bool               boolValue; // Used when type == ED_OPT_BOOL
    const wchar_t*     valueRu;   // Used when type == ED_OPT_CHOICE
    const wchar_t*     valueEn;   // Used when type == ED_OPT_CHOICE (falls back to valueRu if null)
    bool               dimmed;    // Visual dimmed hint (still clickable unless plugin ignores)
};

// Required C-ABI v2 exports
using EdPlugin_QueryInfoFn           = bool(*)(EdPluginInfo* outInfo);
using EdPlugin_InitFn                = bool(*)(const EdPluginHostApi* host, bool enabledInitially);
using EdPlugin_ShutdownFn            = void(*)();
using EdPlugin_SetEnabledFn          = void(*)(bool enabled);

// Optional C-ABI v2 exports
struct EdPluginDescription {
    const wchar_t* descRu; // Russian description for external launchers / tooltips
    const wchar_t* descEn; // English description (falls back to descRu if null)
};

using EdPlugin_GetHooksInstalledFn    = int(*)();
using EdPlugin_GetHooksTotalFn        = int(*)();
using EdPlugin_GetOptionCountFn       = int(*)();
using EdPlugin_GetOptionFn            = bool(*)(int idx, EdPluginOption* outOpt);
using EdPlugin_StepOptionFn           = void(*)(int idx, int dir);
using EdPlugin_SetOptionTextFn        = bool(*)(int idx, const wchar_t* value);
using EdPlugin_OnOverlayToggledFn     = void(*)(bool open);
using EdPlugin_GetTargetGameVersionFn = const char*(*)();
using EdPlugin_GetDescriptionFn       = bool(*)(EdPluginDescription* outDesc);
