// Unit & integration tests for ed_plugin_loader.h (C-ABI v2 Plugin Manager):
//   1. In-memory mock backend: ABI version check, missing exports, empty id,
//      duplicate id deduplication, Init() failure unload, default vs INI
//      enabled state, Toggle(), ShutdownAll(), deterministic id sorting.
//   2. Real Win32 filesystem discovery (`plugins\<folder>\*.dll` + `plugins\*.dll`,
//      ignoring DLLs outside `plugins\` and deeper nested subdirs) and ABI v2
//      verification of the starter template DLL when present.
// Build & run: cl /std:c++20 /utf-8 /O2 /EHsc /W4 test_plugin_loader.cpp && test_plugin_loader.exe
#include "ed_plugin_loader.h"
#include "ed_plugin_sdk.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using namespace edplug;

static int g_Pass = 0, g_Fail = 0;

#define CHECK(expr) do {                                                        \
    if (expr) { ++g_Pass; }                                                     \
    else { ++g_Fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); } \
} while (0)

// ============================================================================
// Mock Plugin Definitions (exercising PluginManager without real DLL hooks)
// ============================================================================
struct MockState {
    int  initCalls     = 0;
    int  shutdownCalls = 0;
    int  setEnCalls    = 0;
    bool lastEnabled   = false;
    int  freeCount     = 0;
};

static MockState g_MAlpha, g_MBeta, g_MFailInit, g_MBadVer, g_MDup, g_MNoExports;

static bool Alpha_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "alpha_hud", L"Альфа", L"Alpha", "1.0.0", true };
    return true;
}
static bool Alpha_Init(const EdPluginHostApi* h, bool en) {
    if (!h || h->apiVersion != ED_PLUGIN_API_VERSION) return false;
    ++g_MAlpha.initCalls;
    g_MAlpha.lastEnabled = en;
    return true;
}
static void Alpha_Shutdown()          { ++g_MAlpha.shutdownCalls; }
static void Alpha_SetEnabled(bool en) { ++g_MAlpha.setEnCalls; g_MAlpha.lastEnabled = en; }
static int  Alpha_HkOk()              { return 2; }
static int  Alpha_HkTot()             { return 2; }

static bool Beta_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "beta_hud", L"Бета", L"Beta", "1.2.0", false };
    return true;
}
static bool Beta_Init(const EdPluginHostApi*, bool en) {
    ++g_MBeta.initCalls;
    g_MBeta.lastEnabled = en;
    return true;
}
static void Beta_Shutdown()          { ++g_MBeta.shutdownCalls; }
static void Beta_SetEnabled(bool en) { ++g_MBeta.setEnCalls; g_MBeta.lastEnabled = en; }

static bool FailInit_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "fail_hud", L"Fail", L"Fail", "1.0.0", true };
    return true;
}
static bool FailInit_Init(const EdPluginHostApi*, bool) { ++g_MFailInit.initCalls; return false; }
static void FailInit_Shutdown()       { ++g_MFailInit.shutdownCalls; }
static void FailInit_SetEnabled(bool) { ++g_MFailInit.setEnCalls; }

static bool BadVer_Query(EdPluginInfo* out) {
    *out = { 999, "badver_hud", L"Bad", L"Bad", "0.1", true };
    return true;
}

static bool EmptyId_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "", L"Empty", L"Empty", "0.1", true };
    return true;
}

static bool DupAlpha_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "alpha_hud", L"Дубль", L"Dup", "9.9.9", true };
    return true;
}
static bool DupAlpha_Init(const EdPluginHostApi*, bool) { ++g_MDup.initCalls; return true; }

struct FakeMod {
    std::unordered_map<std::string, void*> syms;
    MockState* state = nullptr;
};

static std::unordered_map<std::wstring, FakeMod> g_FakeFs;

static void* MockLoad(const wchar_t* path) {
    auto it = g_FakeFs.find(path);
    return (it != g_FakeFs.end()) ? reinterpret_cast<void*>(&it->second) : nullptr;
}
static void MockFree(void* h) {
    if (!h) return;
    auto* fm = reinterpret_cast<FakeMod*>(h);
    if (fm->state) ++fm->state->freeCount;
}
static void* MockSym(void* h, const char* name) {
    if (!h || !name) return nullptr;
    auto* fm = reinterpret_cast<FakeMod*>(h);
    auto it = fm->syms.find(name);
    return (it != fm->syms.end()) ? it->second : nullptr;
}

static void DummyLog(const char*) {}
static bool DummyRu()   { return true; }
static bool DummyOpen() { return false; }

static void TestMockPluginLifecycle() {
    g_MAlpha = {}; g_MBeta = {}; g_MFailInit = {}; g_MBadVer = {}; g_MDup = {}; g_MNoExports = {};
    g_FakeFs.clear();

    g_FakeFs[L"C:\\game\\plugins\\beta.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&Beta_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&Beta_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Beta_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Beta_SetEnabled) } },
        &g_MBeta
    };
    g_FakeFs[L"C:\\game\\plugins\\alpha.dll"] = {
        { { "EdPlugin_QueryInfo",        reinterpret_cast<void*>(&Alpha_Query) },
          { "EdPlugin_Init",             reinterpret_cast<void*>(&Alpha_Init) },
          { "EdPlugin_Shutdown",         reinterpret_cast<void*>(&Alpha_Shutdown) },
          { "EdPlugin_SetEnabled",       reinterpret_cast<void*>(&Alpha_SetEnabled) },
          { "EdPlugin_GetHooksInstalled",reinterpret_cast<void*>(&Alpha_HkOk) },
          { "EdPlugin_GetHooksTotal",    reinterpret_cast<void*>(&Alpha_HkTot) } },
        &g_MAlpha
    };
    g_FakeFs[L"C:\\game\\plugins\\dup_alpha.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&DupAlpha_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&DupAlpha_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Alpha_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Alpha_SetEnabled) } },
        &g_MDup
    };
    g_FakeFs[L"C:\\game\\plugins\\badver.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&BadVer_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&Alpha_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Alpha_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Alpha_SetEnabled) } },
        &g_MBadVer
    };
    g_FakeFs[L"C:\\game\\plugins\\empty_id.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&EmptyId_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&Alpha_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Alpha_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Alpha_SetEnabled) } },
        &g_MBadVer
    };
    g_FakeFs[L"C:\\game\\plugins\\fail_init.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&FailInit_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&FailInit_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&FailInit_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&FailInit_SetEnabled) } },
        &g_MFailInit
    };
    g_FakeFs[L"C:\\game\\plugins\\legacy_qol.dll"] = {
        { { "EdQol_Init", reinterpret_cast<void*>(&Alpha_Init) } }, // missing ABI v2 exports
        &g_MNoExports
    };

    LoaderBackend backend{ &MockLoad, &MockFree, &MockSym, &DummyLog };
    EdPluginHostApi host{ ED_PLUGIN_API_VERSION, &DummyLog, &DummyRu, &DummyOpen,
                          static_cast<uint32_t>(sizeof(EdPluginHostApi)), nullptr, nullptr };

    // Pre-configure beta_hud=true in INI (overrides defaultEnabled=false)
    std::unordered_map<std::string, bool> cfg;
    cfg["beta_hud"] = true;

    std::vector<std::pair<std::wstring, std::wstring>> cands = {
        { L"C:\\game\\plugins\\beta.dll",         L"beta.dll" },
        { L"C:\\game\\plugins\\alpha.dll",        L"alpha.dll" },
        { L"C:\\game\\plugins\\dup_alpha.dll",    L"dup_alpha.dll" },
        { L"C:\\game\\plugins\\badver.dll",       L"badver.dll" },
        { L"C:\\game\\plugins\\empty_id.dll",     L"empty_id.dll" },
        { L"C:\\game\\plugins\\fail_init.dll",    L"fail_init.dll" },
        { L"C:\\game\\plugins\\legacy_qol.dll",   L"legacy_qol.dll" },
        { L"C:\\game\\plugins\\nonexistent.dll",  L"nonexistent.dll" },
    };

    PluginManager mgr;
    bool cfgDirty = false;
    const size_t n = mgr.LoadCandidates(cands, host, backend, cfg, &cfgDirty);
    CHECK(n == 2);
    CHECK(mgr.Plugins().size() == 2);
    CHECK(cfgDirty == true); // alpha_hud was newly added to cfg
    CHECK(mgr.FailedPlugins().size() == 6); // dup, badver, empty_id, fail_init, legacy_qol, nonexistent

    // Sorted alphabetically by id: alpha_hud, beta_hud
    CHECK(mgr.Plugins()[0].id == "alpha_hud");
    CHECK(mgr.Plugins()[0].version == "1.0.0");
    CHECK(mgr.Plugins()[0].enabled == true);
    CHECK(mgr.Plugins()[0].SafeHooksInstalled() == 2);
    CHECK(mgr.Plugins()[0].SafeHooksTotal() == 2);

    CHECK(mgr.Plugins()[1].id == "beta_hud");
    CHECK(mgr.Plugins()[1].enabled == true); // overridden by INI
    CHECK(cfg["alpha_hud"] == true);         // populated from defaultEnabled

    // Rejected plugins were cleanly freed and never left loaded
    CHECK(g_MDup.initCalls == 0 && g_MDup.freeCount == 1);
    CHECK(g_MBadVer.freeCount == 2); // badver + empty_id
    CHECK(g_MFailInit.initCalls == 1 && g_MFailInit.freeCount == 1 && g_MFailInit.shutdownCalls == 0);
    CHECK(g_MNoExports.freeCount == 1);

    // Toggle updates state, config map, and calls plugin SetEnabled
    CHECK(mgr.Toggle(0, cfg));
    CHECK(mgr.Plugins()[0].enabled == false && cfg["alpha_hud"] == false);
    CHECK(g_MAlpha.setEnCalls == 1 && g_MAlpha.lastEnabled == false);
    CHECK(!mgr.Toggle(99, cfg));

    // Reload hot-reloads plugin[0] (alpha_hud): shutdown -> free -> load -> init
    bool reloadDirty = false;
    CHECK(mgr.Reload(0, host, backend, cfg, &reloadDirty));
    CHECK(reloadDirty == false); // alpha_hud already in cfg
    CHECK(g_MAlpha.shutdownCalls == 1 && g_MAlpha.freeCount == 1 && g_MAlpha.initCalls == 2);
    CHECK(mgr.Plugins().size() == 2 && mgr.Plugins()[0].id == "alpha_hud" && mgr.Plugins()[0].enabled == false);

    // ShutdownAll invokes every plugin's shutdown and clears list
    mgr.ShutdownAll(&backend);
    CHECK(mgr.Plugins().empty());
    CHECK(g_MAlpha.shutdownCalls == 2 && g_MAlpha.freeCount == 2);
    CHECK(g_MBeta.shutdownCalls == 1 && g_MBeta.freeCount == 1);
}

// ============================================================================
// SEH protection, optional exports (options/overlay/version), cfgDirty=false
// ============================================================================
static bool CrashQuery(EdPluginInfo*) {
    RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
    return false;
}
static bool CrashInit_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "crash_init", L"Crash", L"Crash", "1.0", true };
    return true;
}
static bool CrashInit_Init(const EdPluginHostApi*, bool) {
    RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0, 0, nullptr);
    return true;
}

static int  g_OptVal = 10;
static bool g_OptBool = true;
static bool g_OvNotified = false;
static bool Opt_Query(EdPluginInfo* out) {
    *out = { ED_PLUGIN_API_VERSION, "opt_plug", L"Опции", L"Opts", "1.0", true };
    return true;
}
static bool Opt_Init(const EdPluginHostApi*, bool) { return true; }
static void Opt_Shutdown() {}
static void Opt_SetEnabled(bool) {}
static int  Opt_GetCount() { return 2; }
static bool Opt_Get(int idx, EdPluginOption* out) {
    if (!out) return false;
    if (idx == 0) {
        *out = { ED_OPT_BOOL, L"Флаг", L"Flag", g_OptBool, nullptr, nullptr, false };
        return true;
    }
    if (idx == 1) {
        *out = { ED_OPT_CHOICE, L"Знач", L"Val", false, L"10", L"10", false };
        return true;
    }
    return false;
}
static void Opt_Step(int idx, int dir) {
    if (idx == 0) g_OptBool = !g_OptBool;
    else if (idx == 1) g_OptVal += (dir < 0 ? -1 : 1);
}
static std::wstring g_OptText = L"init";
static bool Opt_SetText(int idx, const wchar_t* val) {
    if (idx != 0 || !val) return false;
    g_OptText = val;
    return true;
}
static void Opt_OnOverlay(bool open) { g_OvNotified = open; }
static const char* Opt_TargetVer() { return "4.0.0.0"; }
static const char* MockGameVer() { return "4.4.2.1"; }

static void TestSehAndExtendedExports() {
    g_FakeFs.clear();
    MockState stCrashQ{}, stCrashI{}, stOpt{};
    g_FakeFs[L"C:\\p\\crash_q.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&CrashQuery) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&Opt_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Opt_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Opt_SetEnabled) } },
        &stCrashQ
    };
    g_FakeFs[L"C:\\p\\crash_i.dll"] = {
        { { "EdPlugin_QueryInfo",  reinterpret_cast<void*>(&CrashInit_Query) },
          { "EdPlugin_Init",       reinterpret_cast<void*>(&CrashInit_Init) },
          { "EdPlugin_Shutdown",   reinterpret_cast<void*>(&Opt_Shutdown) },
          { "EdPlugin_SetEnabled", reinterpret_cast<void*>(&Opt_SetEnabled) } },
        &stCrashI
    };
    g_FakeFs[L"C:\\p\\opt.dll"] = {
        { { "EdPlugin_QueryInfo",           reinterpret_cast<void*>(&Opt_Query) },
          { "EdPlugin_Init",                reinterpret_cast<void*>(&Opt_Init) },
          { "EdPlugin_Shutdown",            reinterpret_cast<void*>(&Opt_Shutdown) },
          { "EdPlugin_SetEnabled",          reinterpret_cast<void*>(&Opt_SetEnabled) },
          { "EdPlugin_GetOptionCount",      reinterpret_cast<void*>(&Opt_GetCount) },
          { "EdPlugin_GetOption",           reinterpret_cast<void*>(&Opt_Get) },
          { "EdPlugin_StepOption",          reinterpret_cast<void*>(&Opt_Step) },
          { "EdPlugin_SetOptionText",       reinterpret_cast<void*>(&Opt_SetText) },
          { "EdPlugin_OnOverlayToggled",    reinterpret_cast<void*>(&Opt_OnOverlay) },
          { "EdPlugin_GetTargetGameVersion",reinterpret_cast<void*>(&Opt_TargetVer) } },
        &stOpt
    };

    std::vector<std::string> logs;
    static std::vector<std::string>* s_Logs = nullptr;
    s_Logs = &logs;
    auto capLog = [](const char* m) { if (m && s_Logs) s_Logs->emplace_back(m); };

    LoaderBackend backend{ &MockLoad, &MockFree, &MockSym, +capLog };
    EdPluginHostApi host{ ED_PLUGIN_API_VERSION, +capLog, &DummyRu, &DummyOpen,
                          static_cast<uint32_t>(sizeof(EdPluginHostApi)), &MockGameVer, nullptr };

    std::unordered_map<std::string, bool> cfg;
    cfg["opt_plug"] = true;
    cfg["crash_init"] = true;

    std::vector<std::pair<std::wstring, std::wstring>> cands = {
        { L"C:\\p\\crash_q.dll", L"crash_q.dll" },
        { L"C:\\p\\crash_i.dll", L"crash_i.dll" },
        { L"C:\\p\\opt.dll",     L"opt.dll" },
    };

    PluginManager mgr;
    bool cfgDirty = false;
    CHECK(mgr.LoadCandidates(cands, host, backend, cfg, &cfgDirty) == 1);
    CHECK(cfgDirty == false); // all valid ids already in cfg -> INI must not be rewritten
    CHECK(stCrashQ.freeCount == 1);
    CHECK(stCrashI.freeCount == 1);
    CHECK(mgr.FailedPlugins().size() == 2);
    CHECK(mgr.FailedPlugins()[0].reason.find("SEH") != std::string::npos);
    CHECK(mgr.FailedPlugins()[1].reason.find("SEH") != std::string::npos);
    CHECK(!logs.empty());

    const auto& lp = mgr.Plugins()[0];
    CHECK(lp.versionMismatch == true);
    CHECK(lp.SafeOptionCount() == 2);
    EdPluginOption opt{};
    CHECK(lp.SafeGetOption(0, &opt) && opt.type == ED_OPT_BOOL && opt.boolValue == true);
    CHECK(lp.SafeStepOption(0, 0) && g_OptBool == false);
    CHECK(lp.SafeStepOption(1, +1) && g_OptVal == 11);
    CHECK(lp.SafeSetOptionText(0, L"updated") && g_OptText == L"updated");

    g_OvNotified = false;
    mgr.NotifyOverlayToggled(true);
    CHECK(g_OvNotified == true);
    mgr.NotifyOverlayToggled(false);
    CHECK(g_OvNotified == false);

    mgr.ShutdownAll(&backend);
}

static void TestCandidateDiscoveryOrder() {
    CHECK(IsDisabledFolderName(L"my_mod.disabled"));
    CHECK(IsDisabledFolderName(L"MY_MOD.DISABLED"));
    CHECK(IsDisabledFolderName(L".disabled"));
    CHECK(!IsDisabledFolderName(L"disabled_mod"));
    CHECK(!IsDisabledFolderName(L"mod.disabled2"));
    CHECK(!IsDisabledFolderName(L""));

    wchar_t tmpRoot[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, tmpRoot)) { CHECK(false); return; }
    std::wstring dir      = std::wstring(tmpRoot) + L"ed_plug_test_dir";
    std::wstring sub      = dir + L"\\plugins";
    std::wstring subB     = sub + L"\\mod_b";
    std::wstring subA     = sub + L"\\mod_a";
    std::wstring subDis1  = sub + L"\\mod_off.disabled";
    std::wstring subDis2  = sub + L"\\MOD_UP.DISABLED";
    std::wstring deep     = subA + L"\\nested";
    CreateDirectoryW(dir.c_str(), nullptr);

    auto touch = [](const std::wstring& p) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    };
    const std::wstring fRoot1 = dir + L"\\ed_z_hud.dll";
    const std::wstring fRoot2 = dir + L"\\ed_plugin_a.dll";
    const std::wstring fRoot3 = dir + L"\\unrelated.dll";
    touch(fRoot1); touch(fRoot2); touch(fRoot3);

    // Without plugins\ subfolder, nothing must be discovered (root DLLs are ignored)
    CHECK(CollectCandidateDlls(dir.c_str()).empty());

    CreateDirectoryW(sub.c_str(), nullptr);
    CreateDirectoryW(subB.c_str(), nullptr);
    CreateDirectoryW(subA.c_str(), nullptr);
    CreateDirectoryW(subDis1.c_str(), nullptr);
    CreateDirectoryW(subDis2.c_str(), nullptr);
    CreateDirectoryW(deep.c_str(), nullptr);

    const std::wstring fSubB  = subB    + L"\\beta.dll";
    const std::wstring fSubA  = subA    + L"\\alpha.dll";
    const std::wstring fDis1  = subDis1 + L"\\off.dll";
    const std::wstring fDis2  = subDis2 + L"\\up.dll";
    const std::wstring fDeep  = deep    + L"\\ignored_deep.dll";
    const std::wstring fDirZ  = sub     + L"\\zeta.dll";
    const std::wstring fDirA  = sub     + L"\\direct.dll";
    touch(fSubB); touch(fSubA); touch(fDis1); touch(fDis2); touch(fDeep); touch(fDirZ); touch(fDirA);

    const auto cands = CollectCandidateDlls(dir.c_str());
    CHECK(cands.size() == 4);
    // 1-level subfolders first (excluding *.disabled), then direct plugins\*.dll; deeper nested ignored
    if (cands.size() == 4) {
        CHECK(cands[0].second == L"mod_a\\alpha.dll");
        CHECK(cands[1].second == L"mod_b\\beta.dll");
        CHECK(cands[2].second == L"direct.dll");
        CHECK(cands[3].second == L"zeta.dll");
    }

    DeleteFileW(fRoot1.c_str());
    DeleteFileW(fRoot2.c_str());
    DeleteFileW(fRoot3.c_str());
    DeleteFileW(fSubB.c_str());
    DeleteFileW(fSubA.c_str());
    DeleteFileW(fDis1.c_str());
    DeleteFileW(fDis2.c_str());
    DeleteFileW(fDeep.c_str());
    DeleteFileW(fDirZ.c_str());
    DeleteFileW(fDirA.c_str());
    RemoveDirectoryW(deep.c_str());
    RemoveDirectoryW(subDis2.c_str());
    RemoveDirectoryW(subDis1.c_str());
    RemoveDirectoryW(subA.c_str());
    RemoveDirectoryW(subB.c_str());
    RemoveDirectoryW(sub.c_str());
    RemoveDirectoryW(dir.c_str());
}

static void TestTemplatePluginDllExports() {
    // Load starter template DLL if built (QueryInfo only, no Init -> no hooks/threads)
    auto checkDll = [](const wchar_t* dllPath, const char* expectedId, int expectedHooks) {
        HMODULE mod = LoadLibraryW(dllPath);
        if (!mod) {
            std::printf("NOTE: skipping %ls (not built)\n", dllPath);
            return;
        }
        auto qFn   = reinterpret_cast<EdPlugin_QueryInfoFn>(GetProcAddress(mod, "EdPlugin_QueryInfo"));
        auto iFn   = reinterpret_cast<EdPlugin_InitFn>(GetProcAddress(mod, "EdPlugin_Init"));
        auto sFn   = reinterpret_cast<EdPlugin_ShutdownFn>(GetProcAddress(mod, "EdPlugin_Shutdown"));
        auto eFn   = reinterpret_cast<EdPlugin_SetEnabledFn>(GetProcAddress(mod, "EdPlugin_SetEnabled"));
        auto totFn = reinterpret_cast<EdPlugin_GetHooksTotalFn>(GetProcAddress(mod, "EdPlugin_GetHooksTotal"));
        CHECK(qFn && iFn && sFn && eFn && totFn);
        if (qFn) {
            EdPluginInfo info{};
            CHECK(qFn(&info));
            CHECK(info.apiVersion == ED_PLUGIN_API_VERSION);
            CHECK(info.id && std::string(info.id) == expectedId);
            CHECK(info.nameRu && info.nameRu[0] != L'\0');
            CHECK(info.nameEn && info.nameEn[0] != L'\0');
            CHECK(info.version && info.version[0] != '\0');
        }
        if (totFn) {
            CHECK(totFn() == expectedHooks);
        }

        // Offline description inspection
        auto descFn = reinterpret_cast<EdPlugin_GetDescriptionFn>(GetProcAddress(mod, "EdPlugin_GetDescription"));
        CHECK(descFn != nullptr);
        if (descFn) {
            EdPluginDescription d{};
            CHECK(descFn(&d));
            CHECK(d.descRu && d.descRu[0] != L'\0');
            CHECK(d.descEn && d.descEn[0] != L'\0');
        }

        // Offline options inspection & persistence (without EdPlugin_Init)
        auto cntFn  = reinterpret_cast<EdPlugin_GetOptionCountFn>(GetProcAddress(mod, "EdPlugin_GetOptionCount"));
        auto getFn  = reinterpret_cast<EdPlugin_GetOptionFn>(GetProcAddress(mod, "EdPlugin_GetOption"));
        auto stepFn = reinterpret_cast<EdPlugin_StepOptionFn>(GetProcAddress(mod, "EdPlugin_StepOption"));
        CHECK(cntFn && getFn && stepFn);
        if (cntFn && getFn && stepFn) {
            CHECK(cntFn() == 2);
            EdPluginOption o0{}, o1{};
            CHECK(getFn(0, &o0) && o0.type == ED_OPT_BOOL && o0.dimmed == false);
            CHECK(getFn(1, &o1) && o1.type == ED_OPT_CHOICE && o1.dimmed == false);
            const bool origFlag = o0.boolValue;
            stepFn(0, 0);
            EdPluginOption o0After{};
            CHECK(getFn(0, &o0After) && o0After.boolValue == !origFlag);
            // Restore original value & remove temporary INI created next to template DLL
            stepFn(0, 0);
            DeleteFileW(L"..\\plugin-template\\ed_example.ini");
        }
        FreeLibrary(mod);
    };

    checkDll(L"..\\plugin-template\\ed_plugin_example.dll", "example", 0);
}

static std::string g_LastSdkLog;
static void CaptureSdkLog(const char* msg) {
    if (msg) g_LastSdkLog = msg;
}
static bool SdkDummyRu()   { return false; }
static bool SdkDummyOpen() { return true; }

static int g_VtOrigCalls = 0;
static int g_VtHookCalls = 0;
static int FakeOrigSlot(int x) { ++g_VtOrigCalls; return x + 1; }
static int FakeHookSlot(int x) { ++g_VtHookCalls; return x + 100; }

static void TestSdkHelpersAndVTableHook() {
    g_LastSdkLog.clear();
    static constexpr edsdk::PluginDescriptor kDesc = {
        .id             = "sdk_unit",
        .nameRu         = L"Тест SDK",
        .nameEn         = L"SDK Test",
        .version        = "2.3.4",
        .defaultEnabled = false,
        .hooksTotal     = 3,
    };

    EdPluginInfo info{};
    CHECK(edsdk::detail::DispatchQueryInfo(kDesc, &info));
    CHECK(info.apiVersion == ED_PLUGIN_API_VERSION);
    CHECK(std::string(info.id) == "sdk_unit");
    CHECK(std::string(info.version) == "2.3.4");
    CHECK(info.defaultEnabled == false);

    edsdk::Context ctx;
    EdPluginHostApi host{ ED_PLUGIN_API_VERSION, &CaptureSdkLog, &SdkDummyRu, &SdkDummyOpen };
    bool initCalled = false;
    bool enCalled   = false;
    bool shutCalled = false;

    static bool* s_InitFlag = nullptr;
    static bool* s_EnFlag   = nullptr;
    static bool* s_ShutFlag = nullptr;
    s_InitFlag = &initCalled;
    s_EnFlag   = &enCalled;
    s_ShutFlag = &shutCalled;

    auto onInit = [](edsdk::Context& c) -> bool {
        *s_InitFlag = true;
        c.AddInstalledHook();
        c.AddInstalledHook();
        c.Log("hello %d", 7);
        return true;
    };
    auto onEn = [](edsdk::Context&, bool en) {
        *s_EnFlag = en;
    };
    auto onShut = [](edsdk::Context&) {
        *s_ShutFlag = true;
    };

    CHECK(edsdk::detail::DispatchInit(ctx, kDesc, &host, false, +onInit));
    CHECK(initCalled);
    CHECK(ctx.IsEnabled() == false);
    CHECK(ctx.IsOverlayOpen() == true);
    CHECK(ctx.IsOverlayRussian() == false);
    CHECK(ctx.HooksInstalled() == 2);
    CHECK(ctx.HooksTotal() == 3);
    CHECK(g_LastSdkLog == "[sdk_unit] hello 7");

    edsdk::detail::DispatchSetEnabled(ctx, true, +onEn);
    CHECK(ctx.IsEnabled() == true);
    CHECK(enCalled == true);

    edsdk::detail::DispatchShutdown(ctx, +onShut);
    CHECK(ctx.IsEnabled() == false);
    CHECK(shutCalled == true);

    // VTableHook install / call / idempotent restore
    g_VtOrigCalls = 0;
    g_VtHookCalls = 0;
    void* fakeVt[2] = { reinterpret_cast<void*>(&FakeOrigSlot), nullptr };
    edsdk::VTableHook vtHook;
    CHECK(vtHook.Install(fakeVt, 0, reinterpret_cast<void*>(&FakeHookSlot)));
    using SlotFn = int(*)(int);
    CHECK(reinterpret_cast<SlotFn>(fakeVt[0])(5) == 105);
    CHECK(vtHook.Orig<SlotFn>()(5) == 6);
    CHECK(g_VtHookCalls == 1 && g_VtOrigCalls == 1);
    vtHook.Restore();
    vtHook.Restore(); // second restore must be a no-op
    CHECK(fakeVt[0] == reinterpret_cast<void*>(&FakeOrigSlot));

    // MatchBytes & FindPatternAll
    uint8_t fakeCode[] = { 0x48, 0x89, 0x5C, 0xAA, 0x90, 0x48, 0x89, 0x5C, 0xBB, 0x90 };
    static const uint8_t kHead[] = { 0x48, 0x89, 0x5C };
    CHECK(edsdk::MatchBytes(fakeCode, kHead));
    CHECK(!edsdk::MatchBytes(fakeCode + 1, kHead));
    static const int16_t kPat[] = { 0x48, 0x89, 0x5C, -1 };
    edsdk::TextSection fakeTs{ fakeCode, sizeof(fakeCode) };
    std::vector<size_t> hitOffsets;
    const size_t nHits = edsdk::FindPatternAll(fakeTs, kPat, [&](uint8_t* p) {
        hitOffsets.push_back(static_cast<size_t>(p - fakeCode));
        return true;
    });
    CHECK(nHits == 2 && hitOffsets.size() == 2 && hitOffsets[0] == 0 && hitOffsets[1] == 5);

    // Declarative OptionSet (Bool, IntStep, Enum, Action)
    DeleteFileW(L"ed_sdk_unit.ini");
    static volatile LONG s_OptB = 0;
    static volatile LONG s_OptI = 0;
    static volatile LONG s_OptE = 0;
    static int           s_ActHits = 0;
    s_ActHits = 0;
    static const wchar_t* const kModesRu[] = { L"А", L"Б" };
    static const wchar_t* const kModesEn[] = { L"A", L"B" };
    edsdk::OptionSet<4> opts{{
        edsdk::OptionBinding::Bool(L"s", L"b", L"Флаг", L"Flag", &s_OptB, true),
        edsdk::OptionBinding::IntStep(L"s", L"i", L"Шаг", L"Step", &s_OptI, 10, 0, 20, 5, L"%", L"%"),
        edsdk::OptionBinding::Enum(L"s", L"e", L"Режим", L"Mode", &s_OptE, 0, kModesRu, kModesEn, 2),
        edsdk::OptionBinding::Action(L"Сброс", L"Reset", [](edsdk::Context&, int) { ++s_ActHits; }),
    }};
    CHECK(opts.Count() == 4);
    EdPluginOption o{};
    CHECK(opts.Get(ctx, 0, &o) && o.type == ED_OPT_BOOL && o.boolValue == true && o.dimmed == false);
    opts.Step(ctx, 0, 0);
    CHECK(opts.Get(ctx, 0, &o) && o.boolValue == false);
    CHECK(opts.Get(ctx, 1, &o) && o.type == ED_OPT_CHOICE && std::wstring(o.valueEn) == L"10%");
    opts.Step(ctx, 1, +1);
    CHECK(opts.Get(ctx, 1, &o) && std::wstring(o.valueEn) == L"15%");
    opts.Step(ctx, 2, +1);
    CHECK(opts.Get(ctx, 2, &o) && std::wstring(o.valueEn) == L"B");
    opts.Step(ctx, 3, 0);
    CHECK(s_ActHits == 1);
    DeleteFileW(L"ed_sdk_unit.ini");

    // Host ShowToast & GetGameTextSection
    static std::wstring s_LastToast;
    s_LastToast.clear();
    auto capToast = [](const wchar_t* m) { if (m) s_LastToast = m; };
    auto mockText = [](uint8_t** s, size_t* n) -> bool {
        static uint8_t dummy[4] = {};
        *s = dummy; *n = sizeof(dummy);
        return true;
    };
    EdPluginHostApi hostExt{
        ED_PLUGIN_API_VERSION, &CaptureSdkLog, &SdkDummyRu, &SdkDummyOpen,
        static_cast<uint32_t>(sizeof(EdPluginHostApi)), nullptr, nullptr,
        +capToast, +mockText
    };
    CHECK(edsdk::detail::DispatchInit(ctx, kDesc, &hostExt, true, nullptr));
    ctx.ShowToast(L"OK %d", 42);
    CHECK(s_LastToast == L"OK 42");
    CHECK(ctx.GameTextSection().size == 4);
    edsdk::detail::DispatchShutdown(ctx, nullptr);
}

int main() {
    TestMockPluginLifecycle();
    TestSehAndExtendedExports();
    TestCandidateDiscoveryOrder();
    TestTemplatePluginDllExports();
    TestSdkHelpersAndVTableHook();
    std::printf("test_plugin_loader: %d passed, %d failed\n", g_Pass, g_Fail);
    return g_Fail ? 1 : 0;
}
