#pragma once
// ============================================================================
// Generic Plugin Manager for DINPUT8.dll (ED RU FIX, C-ABI v2)
//
// Discovers plugins strictly inside `plugins\` next to DINPUT8.dll:
//   - `plugins\<folder>\*.dll` (recommended: isolated per-plugin folder)
//   - `plugins\*.dll`          (direct single-file drop-in)
// Validates ABI v2 exports, deduplicates by `info.id`, protects plugin calls
// with Win32 SEH (__try/__except), records failure diagnostics for F6 UI,
// supports hot-reload, optional F6 side-panel options, and overlay callbacks.
// Supports injecting a custom DLL loader backend for unit testing.
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ed_plugin_api.h"

namespace edplug {

// ============================================================================
// SEH-protected C-ABI call wrappers (no C++ unwindable objects inside!)
// ============================================================================
namespace seh {

inline bool CallQueryInfo(EdPlugin_QueryInfoFn fn, EdPluginInfo* outInfo, DWORD* outExc) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return false;
    __try {
        return fn(outInfo);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallInit(EdPlugin_InitFn fn, const EdPluginHostApi* host, bool enabled, DWORD* outExc) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return false;
    __try {
        return fn(host, enabled);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallShutdown(EdPlugin_ShutdownFn fn, DWORD* outExc) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return true;
    __try {
        fn();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallSetEnabled(EdPlugin_SetEnabledFn fn, bool enabled, DWORD* outExc) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return true;
    __try {
        fn(enabled);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline int CallIntFn(int (*fn)(), int fallback = 0, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return fallback;
    __try {
        return fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return fallback;
    }
}

inline bool CallGetOption(EdPlugin_GetOptionFn fn, int idx, EdPluginOption* outOpt, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn || !outOpt) return false;
    __try {
        return fn(idx, outOpt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallStepOption(EdPlugin_StepOptionFn fn, int idx, int dir, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return false;
    __try {
        fn(idx, dir);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallSetOptionText(EdPlugin_SetOptionTextFn fn, int idx, const wchar_t* value, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return false;
    __try {
        return fn(idx, value);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline bool CallOnOverlayToggled(EdPlugin_OnOverlayToggledFn fn, bool open, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return true;
    __try {
        fn(open);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return false;
    }
}

inline const char* CallGetTargetGameVersion(EdPlugin_GetTargetGameVersionFn fn, DWORD* outExc = nullptr) noexcept {
    if (outExc) *outExc = 0;
    if (!fn) return nullptr;
    __try {
        return fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outExc) *outExc = GetExceptionCode();
        return nullptr;
    }
}

} // namespace seh

struct LoadedPlugin {
    void*                          handle               = nullptr; // HMODULE for Win32 backend
    std::wstring                   fullPath;
    std::wstring                   relPath;
    std::string                    id;
    std::wstring                   nameRu;
    std::wstring                   nameEn;
    std::string                    version;
    std::string                    targetGameVersion;
    bool                           versionMismatch      = false;
    bool                           enabled              = true;
    EdPlugin_ShutdownFn            shutdown             = nullptr;
    EdPlugin_SetEnabledFn          setEnabled           = nullptr;
    EdPlugin_GetHooksInstalledFn   getHooksOk           = nullptr;
    EdPlugin_GetHooksTotalFn       getHooksTotal        = nullptr;
    EdPlugin_GetOptionCountFn      getOptionCount       = nullptr;
    EdPlugin_GetOptionFn           getOption            = nullptr;
    EdPlugin_StepOptionFn          stepOption           = nullptr;
    EdPlugin_SetOptionTextFn       setOptionText        = nullptr;
    EdPlugin_OnOverlayToggledFn    onOverlayToggled     = nullptr;
    EdPlugin_GetTargetGameVersionFn getTargetGameVersion = nullptr;

    int SafeHooksInstalled() const noexcept { return seh::CallIntFn(getHooksOk, 0); }
    int SafeHooksTotal()     const noexcept { return seh::CallIntFn(getHooksTotal, 0); }
    int SafeOptionCount()    const noexcept {
        if (!getOptionCount || !getOption) return 0;
        const int n = seh::CallIntFn(getOptionCount, 0);
        return n > 0 ? n : 0;
    }
    bool SafeGetOption(int idx, EdPluginOption* outOpt) const noexcept {
        return seh::CallGetOption(getOption, idx, outOpt);
    }
    bool SafeStepOption(int idx, int dir) const noexcept {
        return seh::CallStepOption(stepOption, idx, dir);
    }
    bool SafeSetOptionText(int idx, const wchar_t* value) const noexcept {
        return seh::CallSetOptionText(setOptionText, idx, value);
    }
    bool SafeOnOverlayToggled(bool open) const noexcept {
        return seh::CallOnOverlayToggled(onOverlayToggled, open);
    }
};

struct FailedPlugin {
    std::wstring fullPath;
    std::wstring relPath;
    std::string  id;     // may be empty if failed before QueryInfo
    std::string  reason; // short diagnostic reason (shown in log and F6)
};

struct LoaderBackend {
    void* (*loadModule)(const wchar_t* fullPath) = nullptr;
    void  (*freeModule)(void* handle)            = nullptr;
    void* (*getSymbol)(void* handle, const char* name) = nullptr;
    void  (*logLine)(const char* msg)            = nullptr;
};

inline void* Win32LoadModule(const wchar_t* fullPath) {
    return reinterpret_cast<void*>(LoadLibraryW(fullPath));
}

inline void Win32FreeModule(void* handle) {
    if (handle) FreeLibrary(reinterpret_cast<HMODULE>(handle));
}

inline void* Win32GetSymbol(void* handle, const char* name) {
    if (!handle || !name) return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
}

inline LoaderBackend MakeWin32Backend(void (*logLine)(const char*) = nullptr) {
    LoaderBackend b{};
    b.loadModule = &Win32LoadModule;
    b.freeModule = &Win32FreeModule;
    b.getSymbol  = &Win32GetSymbol;
    b.logLine    = logLine;
    return b;
}

inline std::string WideToUtf8(const wchar_t* ws) {
    if (!ws || !ws[0]) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::wstring ExtractDisplayName(const wchar_t* fullPath, const wchar_t* relPath) {
    if (relPath && relPath[0]) return std::wstring(relPath);
    if (!fullPath || !fullPath[0]) return L"<unknown>";
    const wchar_t* slash = wcsrchr(fullPath, L'\\');
    return std::wstring(slash ? (slash + 1) : fullPath);
}

inline void ScanPattern(const wchar_t* dirPath, const wchar_t* pattern,
                        const wchar_t* relPrefix,
                        std::vector<std::pair<std::wstring, std::wstring>>& outFiles) {
    std::wstring search = std::wstring(dirPath) + L"\\" + pattern;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(search.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring full = std::wstring(dirPath) + L"\\" + fd.cFileName;
        std::wstring rel  = (relPrefix && relPrefix[0])
            ? (std::wstring(relPrefix) + L"\\" + fd.cFileName)
            : std::wstring(fd.cFileName);
        outFiles.emplace_back(std::move(full), std::move(rel));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

inline bool IsDisabledFolderName(const wchar_t* name) {
    if (!name) return false;
    static constexpr wchar_t kSuffix[] = L".disabled";
    static constexpr size_t  kSuffixLen = (sizeof(kSuffix) / sizeof(kSuffix[0])) - 1;
    const size_t len = wcslen(name);
    return len >= kSuffixLen && _wcsicmp(name + (len - kSuffixLen), kSuffix) == 0;
}

inline std::vector<std::pair<std::wstring, std::wstring>> CollectCandidateDlls(const wchar_t* baseDir) {
    std::vector<std::pair<std::wstring, std::wstring>> candidates;
    if (!baseDir || !baseDir[0]) return candidates;

    // Scan strictly inside <baseDir>\plugins\ (never load DLLs from baseDir):
    //   1. Per-plugin subfolders: plugins\<name>\*.dll (1 level deep, skip *.disabled)
    //   2. Direct files:          plugins\*.dll        (sorted by filename)
    std::wstring pluginsDir = std::wstring(baseDir) + L"\\plugins";
    const DWORD attr = GetFileAttributesW(pluginsDir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return candidates;
    }

    // 1. One-level subdirectories inside `plugins\`
    std::vector<std::wstring> subDirs;
    {
        std::wstring dirSearch = pluginsDir + L"\\*";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(dirSearch.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                if (IsDisabledFolderName(fd.cFileName)) continue;
                subDirs.emplace_back(fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(subDirs.begin(), subDirs.end(),
                  [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    }

    for (const auto& subName : subDirs) {
        std::wstring subPath = pluginsDir + L"\\" + subName;
        std::vector<std::pair<std::wstring, std::wstring>> subFiles;
        ScanPattern(subPath.c_str(), L"*.dll", subName.c_str(), subFiles);
        std::sort(subFiles.begin(), subFiles.end(),
                  [](const auto& a, const auto& b) { return _wcsicmp(a.second.c_str(), b.second.c_str()) < 0; });
        for (auto& f : subFiles) candidates.push_back(std::move(f));
    }

    // 2. Direct DLLs inside `plugins\`
    std::vector<std::pair<std::wstring, std::wstring>> directFiles;
    ScanPattern(pluginsDir.c_str(), L"*.dll", nullptr, directFiles);
    std::sort(directFiles.begin(), directFiles.end(),
              [](const auto& a, const auto& b) { return _wcsicmp(a.second.c_str(), b.second.c_str()) < 0; });
    for (auto& f : directFiles) candidates.push_back(std::move(f));

    return candidates;
}

class PluginManager {
public:
    bool TryLoadOne(const wchar_t* fullPath,
                    const EdPluginHostApi& hostApi,
                    const LoaderBackend& backend,
                    std::unordered_map<std::string, bool>& enabledCfg,
                    std::unordered_set<std::string>& seenIds,
                    const wchar_t* relPath = nullptr,
                    bool* cfgDirty = nullptr) {
        if (!fullPath || !backend.loadModule || !backend.freeModule || !backend.getSymbol) return false;

        const std::wstring dispW = ExtractDisplayName(fullPath, relPath);
        const std::string  dispU = WideToUtf8(dispW.c_str());

        auto recordFail = [&](const std::string& id, const std::string& reason) {
            FailedPlugin fp{};
            fp.fullPath = fullPath;
            fp.relPath  = dispW;
            fp.id       = id;
            fp.reason   = reason;
            failedPlugins_.push_back(std::move(fp));
            if (backend.logLine) {
                char buf[384];
                if (!id.empty()) {
                    snprintf(buf, sizeof(buf), "[plugins] FAILED '%s' (%s): %s",
                             dispU.c_str(), id.c_str(), reason.c_str());
                } else {
                    snprintf(buf, sizeof(buf), "[plugins] FAILED '%s': %s",
                             dispU.c_str(), reason.c_str());
                }
                backend.logLine(buf);
            }
        };

        SetLastError(0);
        void* mod = backend.loadModule(fullPath);
        if (!mod) {
            const DWORD err = GetLastError();
            char reason[64];
            snprintf(reason, sizeof(reason), "LoadLibrary err=%lu", static_cast<unsigned long>(err));
            recordFail({}, reason);
            return false;
        }

        auto queryFn    = reinterpret_cast<EdPlugin_QueryInfoFn>(backend.getSymbol(mod, "EdPlugin_QueryInfo"));
        auto initFn     = reinterpret_cast<EdPlugin_InitFn>(backend.getSymbol(mod, "EdPlugin_Init"));
        auto shutdownFn = reinterpret_cast<EdPlugin_ShutdownFn>(backend.getSymbol(mod, "EdPlugin_Shutdown"));
        auto setEnFn    = reinterpret_cast<EdPlugin_SetEnabledFn>(backend.getSymbol(mod, "EdPlugin_SetEnabled"));
        if (!queryFn || !initFn || !shutdownFn || !setEnFn) {
            backend.freeModule(mod);
            recordFail({}, "missing ABI v2 exports");
            return false;
        }

        EdPluginInfo info{};
        DWORD exc = 0;
        const bool qOk = seh::CallQueryInfo(queryFn, &info, &exc);
        if (exc != 0) {
            backend.freeModule(mod);
            char reason[64];
            snprintf(reason, sizeof(reason), "SEH 0x%08lX in QueryInfo", static_cast<unsigned long>(exc));
            recordFail({}, reason);
            return false;
        }
        if (!qOk) {
            backend.freeModule(mod);
            recordFail({}, "QueryInfo returned false");
            return false;
        }
        if (info.apiVersion != ED_PLUGIN_API_VERSION) {
            backend.freeModule(mod);
            char reason[64];
            snprintf(reason, sizeof(reason), "wrong apiVersion (%u != %u)",
                     info.apiVersion, ED_PLUGIN_API_VERSION);
            recordFail(info.id ? info.id : "", reason);
            return false;
        }
        if (!info.id || !info.id[0]) {
            backend.freeModule(mod);
            recordFail({}, "empty plugin id");
            return false;
        }

        std::string id(info.id);
        if (!seenIds.insert(id).second) {
            backend.freeModule(mod);
            recordFail(id, "duplicate id");
            return false;
        }

        bool enabled = info.defaultEnabled;
        auto it = enabledCfg.find(id);
        if (it != enabledCfg.end()) {
            enabled = it->second;
        } else {
            enabledCfg[id] = enabled;
            if (cfgDirty) *cfgDirty = true;
        }

        exc = 0;
        const bool initOk = seh::CallInit(initFn, &hostApi, enabled, &exc);
        if (exc != 0) {
            seenIds.erase(id);
            backend.freeModule(mod);
            char reason[64];
            snprintf(reason, sizeof(reason), "SEH 0x%08lX in Init", static_cast<unsigned long>(exc));
            recordFail(id, reason);
            return false;
        }
        if (!initOk) {
            seenIds.erase(id);
            backend.freeModule(mod);
            recordFail(id, "Init failed");
            return false;
        }

        LoadedPlugin lp{};
        lp.handle               = mod;
        lp.fullPath             = fullPath;
        lp.relPath              = dispW;
        lp.id                   = std::move(id);
        lp.nameRu               = info.nameRu ? info.nameRu : L"Plugin";
        lp.nameEn               = info.nameEn ? info.nameEn : lp.nameRu;
        lp.version              = info.version ? info.version : "?";
        lp.enabled              = enabled;
        lp.shutdown             = shutdownFn;
        lp.setEnabled           = setEnFn;
        lp.getHooksOk           = reinterpret_cast<EdPlugin_GetHooksInstalledFn>(backend.getSymbol(mod, "EdPlugin_GetHooksInstalled"));
        lp.getHooksTotal        = reinterpret_cast<EdPlugin_GetHooksTotalFn>(backend.getSymbol(mod, "EdPlugin_GetHooksTotal"));
        lp.getOptionCount       = reinterpret_cast<EdPlugin_GetOptionCountFn>(backend.getSymbol(mod, "EdPlugin_GetOptionCount"));
        lp.getOption            = reinterpret_cast<EdPlugin_GetOptionFn>(backend.getSymbol(mod, "EdPlugin_GetOption"));
        lp.stepOption           = reinterpret_cast<EdPlugin_StepOptionFn>(backend.getSymbol(mod, "EdPlugin_StepOption"));
        lp.setOptionText        = reinterpret_cast<EdPlugin_SetOptionTextFn>(backend.getSymbol(mod, "EdPlugin_SetOptionText"));
        lp.onOverlayToggled     = reinterpret_cast<EdPlugin_OnOverlayToggledFn>(backend.getSymbol(mod, "EdPlugin_OnOverlayToggled"));
        lp.getTargetGameVersion = reinterpret_cast<EdPlugin_GetTargetGameVersionFn>(backend.getSymbol(mod, "EdPlugin_GetTargetGameVersion"));

        if (lp.getTargetGameVersion) {
            const char* tv = seh::CallGetTargetGameVersion(lp.getTargetGameVersion);
            if (tv && tv[0]) {
                lp.targetGameVersion = tv;
                if (hostApi.structSize >= sizeof(EdPluginHostApi) && hostApi.GetGameVersion) {
                    const char* gv = hostApi.GetGameVersion();
                    if (gv && gv[0] && strcmp(gv, "unknown") != 0 && lp.targetGameVersion != gv) {
                        lp.versionMismatch = true;
                        if (backend.logLine) {
                            char warn[256];
                            snprintf(warn, sizeof(warn),
                                     "[plugins] WARNING '%s': targetGameVersion=%s != exe=%s",
                                     lp.id.c_str(), lp.targetGameVersion.c_str(), gv);
                            backend.logLine(warn);
                        }
                    }
                }
            }
        }

        plugins_.push_back(std::move(lp));
        return true;
    }

    size_t LoadCandidates(const std::vector<std::pair<std::wstring, std::wstring>>& candidates,
                          const EdPluginHostApi& hostApi,
                          const LoaderBackend& backend,
                          std::unordered_map<std::string, bool>& enabledCfg,
                          bool* cfgDirty = nullptr) {
        std::unordered_set<std::string> seenIds;
        for (const auto& p : plugins_) seenIds.insert(p.id);
        size_t loaded = 0;
        for (const auto& c : candidates) {
            if (TryLoadOne(c.first.c_str(), hostApi, backend, enabledCfg, seenIds,
                           c.second.c_str(), cfgDirty)) {
                ++loaded;
            }
        }
        std::sort(plugins_.begin(), plugins_.end(),
                  [](const LoadedPlugin& a, const LoadedPlugin& b) { return a.id < b.id; });
        return loaded;
    }

    size_t DiscoverAndLoad(const wchar_t* baseDir,
                           const EdPluginHostApi& hostApi,
                           const LoaderBackend& backend,
                           std::unordered_map<std::string, bool>& enabledCfg,
                           bool* cfgDirty = nullptr) {
        failedPlugins_.clear();
        const auto candidates = CollectCandidateDlls(baseDir);
        return LoadCandidates(candidates, hostApi, backend, enabledCfg, cfgDirty);
    }

    bool Toggle(size_t idx, std::unordered_map<std::string, bool>& enabledCfg) {
        if (idx >= plugins_.size()) return false;
        auto& p = plugins_[idx];
        p.enabled = !p.enabled;
        enabledCfg[p.id] = p.enabled;
        DWORD exc = 0;
        seh::CallSetEnabled(p.setEnabled, p.enabled, &exc);
        return true;
    }

    bool Reload(size_t idx,
                const EdPluginHostApi& hostApi,
                const LoaderBackend& backend,
                std::unordered_map<std::string, bool>& enabledCfg,
                bool* cfgDirty = nullptr) {
        if (idx >= plugins_.size() || !backend.freeModule) return false;

        const std::wstring fullPath = plugins_[idx].fullPath;
        const std::wstring relPath  = plugins_[idx].relPath;
        const std::string  oldId    = plugins_[idx].id;

        DWORD exc = 0;
        if (!seh::CallShutdown(plugins_[idx].shutdown, &exc) && backend.logLine) {
            char buf[160];
            snprintf(buf, sizeof(buf), "[plugins] SEH 0x%08lX in Shutdown during Reload of '%s'",
                     static_cast<unsigned long>(exc), oldId.c_str());
            backend.logLine(buf);
        }
        if (plugins_[idx].handle) {
            backend.freeModule(plugins_[idx].handle);
        }
        plugins_.erase(plugins_.begin() + static_cast<ptrdiff_t>(idx));

        // Remove stale failed entry for the same path if any
        failedPlugins_.erase(
            std::remove_if(failedPlugins_.begin(), failedPlugins_.end(),
                           [&](const FailedPlugin& f) { return _wcsicmp(f.fullPath.c_str(), fullPath.c_str()) == 0; }),
            failedPlugins_.end());

        std::unordered_set<std::string> seenIds;
        for (const auto& p : plugins_) seenIds.insert(p.id);

        const bool ok = TryLoadOne(fullPath.c_str(), hostApi, backend, enabledCfg, seenIds,
                                   relPath.c_str(), cfgDirty);
        std::sort(plugins_.begin(), plugins_.end(),
                  [](const LoadedPlugin& a, const LoadedPlugin& b) { return a.id < b.id; });
        return ok;
    }

    void NotifyOverlayToggled(bool open) const {
        for (const auto& p : plugins_) {
            if (p.onOverlayToggled) {
                p.SafeOnOverlayToggled(open);
            }
        }
    }

    void ShutdownAll(const LoaderBackend* freeBackend = nullptr) {
        for (auto& p : plugins_) {
            DWORD exc = 0;
            seh::CallShutdown(p.shutdown, &exc);
            p.shutdown         = nullptr;
            p.setEnabled       = nullptr;
            p.onOverlayToggled = nullptr;
            if (freeBackend && freeBackend->freeModule && p.handle) {
                freeBackend->freeModule(p.handle);
                p.handle = nullptr;
            }
        }
        plugins_.clear();
    }

    const std::vector<LoadedPlugin>& Plugins()       const noexcept { return plugins_; }
    std::vector<LoadedPlugin>&       Plugins()             noexcept { return plugins_; }
    const std::vector<FailedPlugin>& FailedPlugins() const noexcept { return failedPlugins_; }
    void ClearFailed() noexcept { failedPlugins_.clear(); }

private:
    std::vector<LoadedPlugin> plugins_;
    std::vector<FailedPlugin> failedPlugins_;
};

} // namespace edplug
