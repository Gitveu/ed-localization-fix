#pragma once
// ============================================================================
// ED RU FIX Plugin SDK (single-include template for C-ABI v2 plugins)
//
// Standard plugin structure:
//   #include "ed_plugin_sdk.h"
//
//   static constexpr edsdk::PluginDescriptor kPlugin = {
//       .id             = "my_plugin",
//       .nameRu         = L"Мой плагин",
//       .nameEn         = L"My Plugin",
//       .version        = "1.0.0",
//       .defaultEnabled = true,
//       .hooksTotal     = 0,
//   };
//
//   static bool OnInit(edsdk::Context& ctx) { ... return true; }
//   static void OnShutdown(edsdk::Context& ctx) { ... }
//   static void OnEnabledChanged(edsdk::Context& ctx, bool enabled) { ... }
//
//   ED_DEFINE_PLUGIN(kPlugin, OnInit, OnShutdown, OnEnabledChanged)
//
// Optional F6 side-panel options / callbacks:
//   ED_DEFINE_PLUGIN_OPTIONS(OnGetOptionCount, OnGetOption, OnStepOption)
//   ED_DEFINE_PLUGIN_OVERLAY_CALLBACK(OnOverlayToggled)
//   ED_DEFINE_PLUGIN_TARGET_GAME_VERSION("4.4.2.1")
//
// Per-plugin logs are written to `<plugin_dir>\ed_<id>.log` (with automatic
// rotation to `ed_<id>.prev.log` on init), keeping `ed_cyrillic_font.log` clean.
//
// See docs/PLUGINS.md for the full developer guide and C-ABI v2 reference.
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "ed_plugin_api.h"
#include "ed_hook_util.h"

namespace edsdk {

// Re-export hooking and Win32 overlay helpers under a single namespace.
using edutil::TextSection;
using edutil::GetTextSection;
using edutil::FindPattern;
using edutil::FindPatternAll;
using edutil::MatchBytes;
using edutil::ResolveRel32Call;
using edutil::ResolveRipRel;
using edutil::DetourN;
using edutil::PatchVTableSlot;
using edutil::VTableHook;
using edutil::GetSiblingPath;
using edutil::IsOurProcessForeground;
using edutil::FillBox;
using edutil::ClampAlpha;
using edutil::AlphaToPct;
using edutil::StepAlpha;
using edutil::ClampRectToMonitor;

struct PluginDescriptor {
    const char*    id             = nullptr; // stable ASCII key for INI & deduplication
    const wchar_t* nameRu         = nullptr; // Russian label in F6 menu
    const wchar_t* nameEn         = nullptr; // English label in F6 menu
    const char*    version        = "1.0.0"; // plugin version string
    bool           defaultEnabled = true;    // initial state when absent from ed_loc_config.ini
    int            hooksTotal     = 0;       // expected hooks count shown in F6 (0 if none)
    const wchar_t* descRu         = nullptr; // optional Russian description for external launchers
    const wchar_t* descEn         = nullptr; // optional English description for external launchers
};

class Context {
public:
    constexpr Context() noexcept = default;

    HMODULE SelfModule() const noexcept { return selfModule_; }
    HMODULE GameModule() const noexcept { return GetModuleHandleW(nullptr); }
    TextSection GameTextSection() const noexcept {
        if (host_.structSize >= sizeof(EdPluginHostApi) && host_.GetGameTextSection) {
            TextSection ts{};
            if (host_.GetGameTextSection(&ts.start, &ts.size) && ts.start) {
                return ts;
            }
        }
        return GetTextSection(GameModule());
    }
    const EdPluginHostApi& HostApi() const noexcept { return host_; }
    const char* PluginId() const noexcept { return pluginId_ ? pluginId_ : "plugin"; }

    const char* GameVersion() const noexcept {
        if (host_.structSize >= offsetof(EdPluginHostApi, GetGameVersion) + sizeof(host_.GetGameVersion) &&
            host_.GetGameVersion) {
            const char* v = host_.GetGameVersion();
            return v ? v : "";
        }
        return "";
    }

    // Shows a non-activating 1.5s corner toast via DINPUT8.dll (thread-safe, no-op offline).
    void ShowToast(const wchar_t* fmt, ...) const {
        if (!fmt || !IsInitialized()) return;
        if (host_.structSize < offsetof(EdPluginHostApi, ShowToast) + sizeof(host_.ShowToast) ||
            !host_.ShowToast) {
            return;
        }
        wchar_t buf[160] = {};
        va_list ap;
        va_start(ap, fmt);
        _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
        va_end(ap);
        host_.ShowToast(buf);
    }

    // Shared cached AOB search via host (falls back to local .text scan if unavailable).
    uint8_t* FindPattern(const int16_t* pat, size_t patLen) const {
        if (host_.structSize >= offsetof(EdPluginHostApi, FindPattern) + sizeof(host_.FindPattern) &&
            host_.FindPattern) {
            return host_.FindPattern(pat, patLen);
        }
        return edutil::FindPattern(GameTextSection(), pat, patLen);
    }

    template <size_t N>
    uint8_t* FindPattern(const int16_t (&pat)[N]) const {
        return FindPattern(pat, N);
    }

    bool IsEnabled() const noexcept {
        return InterlockedCompareExchange(const_cast<volatile LONG*>(&enabled_), 0, 0) != 0;
    }

    // True only after EdPlugin_Init() has run (false during offline inspection by external tools).
    bool IsInitialized() const noexcept {
        return InterlockedCompareExchange(const_cast<volatile LONG*>(&initialized_), 0, 0) != 0;
    }

    // True when running in-game with the plugin's master toggle disabled.
    bool IsDimmedByMaster() const noexcept {
        return IsInitialized() && !IsEnabled();
    }

    bool IsOverlayOpen() const noexcept {
        return host_.IsOverlayOpen && host_.IsOverlayOpen();
    }

    bool IsOverlayRussian() const noexcept {
        return host_.IsOverlayRussian ? host_.IsOverlayRussian() : true;
    }

    void SetHooksInstalled(int count) noexcept {
        InterlockedExchange(&hooksInstalled_, static_cast<LONG>(count));
    }

    int AddInstalledHook() noexcept {
        return static_cast<int>(InterlockedIncrement(&hooksInstalled_));
    }

    int HooksInstalled() const noexcept {
        return static_cast<int>(
            InterlockedCompareExchange(const_cast<volatile LONG*>(&hooksInstalled_), 0, 0));
    }

    int HooksTotal() const noexcept { return hooksTotal_; }

    // Resolves "<plugin_dir>\ed_<id>.log" (or ".prev.log" when prev=true).
    bool GetLogPath(wchar_t outPath[MAX_PATH], bool prev = false) const {
        if (!selfModule_) return false;
        wchar_t defName[128] = {};
        BuildSanitizedFileName(defName, 128, prev ? L".prev.log" : L".log");
        return edutil::GetSiblingPath(selfModule_, defName, outPath);
    }

    // Writes "[HH:MM:SS] [<plugin_id>] <message>" into "<plugin_dir>\ed_<id>.log"
    // (rotates previous log to ".prev.log" once per session).
    // Falls back to host_.LogLine when no DLL module is attached (e.g. unit tests).
    void Log(const char* fmt, ...) const {
        if (!fmt) return;
        char msg[448];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);

        char line[512];
        snprintf(line, sizeof(line), "[%s] %s", PluginId(), msg);
        WritePluginLogLine(line);
    }

    // Writes an unprefixed formatted line into "<plugin_dir>\ed_<id>.log".
    void LogRaw(const char* fmt, ...) const {
        if (!fmt) return;
        char line[512];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        WritePluginLogLine(line);
    }

    // Explicitly emits a critical line to the main host log (ed_cyrillic_font.log).
    void LogHost(const char* fmt, ...) const {
        if (!fmt || !host_.LogLine) return;
        char msg[448];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);

        char line[512];
        snprintf(line, sizeof(line), "[%s] %s", PluginId(), msg);
        host_.LogLine(line);
    }

    bool GetSiblingPath(const wchar_t* filename, wchar_t outPath[MAX_PATH]) const {
        return edutil::GetSiblingPath(selfModule_, filename, outPath);
    }

    // Resolves "<plugin_dir>\ed_<id>.ini" (or custom filename next to the DLL).
    bool GetIniPath(wchar_t outPath[MAX_PATH], const wchar_t* filename = nullptr) const {
        if (filename && filename[0] != L'\0') {
            return edutil::GetSiblingPath(selfModule_, filename, outPath);
        }
        wchar_t defName[128] = {};
        BuildSanitizedFileName(defName, 128, L".ini");
        return edutil::GetSiblingPath(selfModule_, defName, outPath);
    }

    int ReadIniInt(const wchar_t* section, const wchar_t* key, int defaultValue,
                   const wchar_t* filename = nullptr) const {
        wchar_t ini[MAX_PATH] = {};
        if (!GetIniPath(ini, filename)) return defaultValue;
        return static_cast<int>(GetPrivateProfileIntW(section, key, defaultValue, ini));
    }

    bool WriteIniInt(const wchar_t* section, const wchar_t* key, int value,
                     const wchar_t* filename = nullptr) const {
        wchar_t ini[MAX_PATH] = {};
        if (!GetIniPath(ini, filename)) return false;
        wchar_t buf[32] = {};
        swprintf_s(buf, L"%d", value);
        return WritePrivateProfileStringW(section, key, buf, ini) != FALSE;
    }

    size_t ReadIniString(const wchar_t* section, const wchar_t* key, const wchar_t* defaultValue,
                         wchar_t* outBuf, size_t outChars,
                         const wchar_t* filename = nullptr) const {
        if (!outBuf || outChars == 0) return 0;
        wchar_t ini[MAX_PATH] = {};
        if (!GetIniPath(ini, filename)) {
            if (defaultValue) wcsncpy_s(outBuf, outChars, defaultValue, _TRUNCATE);
            else outBuf[0] = L'\0';
            return wcslen(outBuf);
        }
        return static_cast<size_t>(GetPrivateProfileStringW(
            section, key, defaultValue ? defaultValue : L"",
            outBuf, static_cast<DWORD>(outChars), ini));
    }

    bool WriteIniString(const wchar_t* section, const wchar_t* key, const wchar_t* value,
                        const wchar_t* filename = nullptr) const {
        wchar_t ini[MAX_PATH] = {};
        if (!GetIniPath(ini, filename)) return false;
        return WritePrivateProfileStringW(section, key, value ? value : L"", ini) != FALSE;
    }

    // Internal hooks used by ED_DEFINE_PLUGIN dispatchers.
    void SetSelfModule(HMODULE mod) noexcept { selfModule_ = mod; }

    void BindDescriptor(const PluginDescriptor& desc) noexcept {
        pluginId_   = desc.id ? desc.id : "plugin";
        hooksTotal_ = desc.hooksTotal;
    }

    void BindHost(const EdPluginHostApi& host, const PluginDescriptor& desc,
                  bool enabledInitially) noexcept {
        host_       = host;
        pluginId_   = desc.id ? desc.id : "plugin";
        hooksTotal_ = desc.hooksTotal;
        InterlockedExchange(&hooksInstalled_, 0);
        InterlockedExchange(&enabled_, enabledInitially ? 1 : 0);
        InterlockedExchange(&initialized_, 1);

        AcquireSRWLockExclusive(&logLock_);
        logBytes_    = 0;
        logRotated_  = false;
        logCapNoted_ = false;
        ReleaseSRWLockExclusive(&logLock_);
    }

    void MarkShutdown() noexcept {
        InterlockedExchange(&enabled_, 0);
        InterlockedExchange(&initialized_, 0);
    }

    void SetEnabledFlag(bool enabled) noexcept {
        InterlockedExchange(&enabled_, enabled ? 1 : 0);
    }

private:
    static constexpr size_t kLogMaxBytes = 512 * 1024;

    void BuildSanitizedFileName(wchar_t* outBuf, size_t outCap, const wchar_t* ext) const {
        const size_t extLen = ext ? wcslen(ext) : 0;
        wcscpy_s(outBuf, outCap, L"ed_");
        size_t pos = 3;
        const char* id = PluginId();
        for (size_t i = 0; id[i] != '\0' && pos + extLen + 1 < outCap; ++i) {
            const unsigned char c = static_cast<unsigned char>(id[i]);
            const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '_' || c == '-';
            outBuf[pos++] = safe ? static_cast<wchar_t>(c) : L'_';
        }
        if (ext && pos + extLen < outCap) {
            wcscpy_s(outBuf + pos, outCap - pos, ext);
        } else {
            outBuf[pos] = L'\0';
        }
    }

    void WritePluginLogLine(const char* line) const {
        if (!line) return;
        if (!selfModule_) {
            if (host_.LogLine) host_.LogLine(line);
            return;
        }
        // Do not create or rotate game logs during offline inspection (before EdPlugin_Init).
        if (!IsInitialized()) return;

        wchar_t curPath[MAX_PATH] = {};
        if (!GetLogPath(curPath, false)) {
            if (host_.LogLine) host_.LogLine(line);
            return;
        }

        AcquireSRWLockExclusive(&logLock_);
        if (!logRotated_) {
            logRotated_ = true;
            wchar_t prevPath[MAX_PATH] = {};
            if (GetLogPath(prevPath, true)) {
                MoveFileExW(curPath, prevPath, MOVEFILE_REPLACE_EXISTING);
            }
        }

        if (logBytes_ >= kLogMaxBytes) {
            if (!logCapNoted_) {
                logCapNoted_ = true;
                HANDLE hf = CreateFileW(curPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hf != INVALID_HANDLE_VALUE) {
                    static constexpr char kCapMsg[] = "[log] Session log cap (512 KB) reached; suppressing further messages.\r\n";
                    DWORD written = 0;
                    WriteFile(hf, kCapMsg, static_cast<DWORD>(sizeof(kCapMsg) - 1), &written, nullptr);
                    CloseHandle(hf);
                }
            }
            ReleaseSRWLockExclusive(&logLock_);
            return;
        }

        SYSTEMTIME st{};
        GetLocalTime(&st);
        char full[576];
        const int n = snprintf(full, sizeof(full), "[%02u:%02u:%02u] %s\r\n",
                               st.wHour, st.wMinute, st.wSecond, line);
        if (n > 0) {
            const DWORD toWrite = static_cast<DWORD>(
                n < static_cast<int>(sizeof(full)) ? n : static_cast<int>(sizeof(full) - 1));
            HANDLE hf = CreateFileW(curPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(hf, full, toWrite, &written, nullptr);
                CloseHandle(hf);
                logBytes_ += written;
            }
        }
        ReleaseSRWLockExclusive(&logLock_);
    }

    HMODULE         selfModule_     = nullptr;
    EdPluginHostApi host_{};
    const char*     pluginId_       = "plugin";
    volatile LONG   enabled_        = 0;
    volatile LONG   initialized_    = 0;
    volatile LONG   hooksInstalled_ = 0;
    int             hooksTotal_     = 0;
    mutable SRWLOCK logLock_        = SRWLOCK_INIT;
    mutable size_t  logBytes_       = 0;
    mutable bool    logRotated_     = false;
    mutable bool    logCapNoted_    = false;
};

// Singleton runtime context for the current plugin DLL.
// Constant-initialized (safe inside DllMain / loader lock).
inline Context& Runtime() noexcept {
    static Context s_ctx;
    return s_ctx;
}

// ============================================================================
// Reusable Layered HUD Window Helper (eliminates Win32 boilerplate in plugins)
// ============================================================================
struct HudWindow {
    HWND hwnd    = nullptr;
    int  x       = 0;
    int  y       = 0;
    int  w       = 240;
    int  h       = 64;
    int  alpha   = 210;
    bool movable = false;

    bool Create(HMODULE hInst, const wchar_t* className, WNDPROC wndProc,
                int initX, int initY, int initW, int initH, int initAlpha = 210,
                void* userParam = nullptr) {
        x     = initX;
        y     = initY;
        w     = initW;
        h     = initH;
        alpha = ClampAlpha(initAlpha);

        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = wndProc;
        wc.hInstance     = hInst;
        wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32646)); // IDC_SIZEALL
        wc.lpszClassName = className;
        RegisterClassExW(&wc);

        ClampRectToMonitor(x, y, w, h);
        hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
            className, L"", WS_POPUP,
            x, y, w, h, nullptr, nullptr, hInst, userParam);
        if (!hwnd) return false;
        SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
        return true;
    }

    void Destroy(HMODULE hInst, const wchar_t* className) {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (hInst && className) UnregisterClassW(className, hInst);
    }

    void SetAlpha(int newAlpha) {
        alpha = ClampAlpha(newAlpha);
        if (hwnd) SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
    }

    void SetPosition(int nx, int ny) {
        x = nx;
        y = ny;
        ClampRectToMonitor(x, y, w, h);
        if (hwnd) {
            SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    void SetSize(int nw, int nh) {
        if (nw == w && nh == h) return;
        w = nw;
        h = nh;
        ClampRectToMonitor(x, y, w, h);
        if (hwnd) {
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
        }
    }

    // Updates click-through style and visibility in one call from WM_TIMER.
    void SyncState(bool shouldShow, bool allowDrag) {
        if (!hwnd) return;
        if (!shouldShow) {
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            return;
        }
        const LONG_PTR ex   = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        const LONG_PTR want = allowDrag ? (ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT))
                                        : (ex | static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
        if (want != ex) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
        movable = allowDrag;

        if (!IsWindowVisible(hwnd)) {
            ClampRectToMonitor(x, y, w, h);
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    template <typename PaintFn>
    static void DoubleBufferedPaint(HWND target, PaintFn&& draw) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(target, &ps);
        RECT rc{};
        GetClientRect(target, &rc);
        const int cw = rc.right - rc.left;
        const int ch = rc.bottom - rc.top;
        if (cw > 0 && ch > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);
            draw(mem, cw, ch);
            BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(target, &ps);
    }
};

// ============================================================================
// Declarative F6 / Offline Option Table (binds INI + volatile LONG automatically)
// ============================================================================
enum class OptionKind : uint8_t { Bool, IntStep, Enum, Action };

struct OptionBinding {
    OptionKind     kind         = OptionKind::Bool;
    const wchar_t* iniSection   = L"settings";
    const wchar_t* iniKey       = nullptr;
    const wchar_t* labelRu      = nullptr;
    const wchar_t* labelEn      = nullptr;
    volatile LONG* valuePtr     = nullptr;
    int            defaultVal   = 0;
    int            minVal       = 0;
    int            maxVal       = 1;
    int            stepVal      = 1;
    const wchar_t* unitRu       = nullptr; // e.g. L"%" or L" с" for IntStep
    const wchar_t* unitEn       = nullptr;
    const wchar_t* const* enumRu = nullptr;
    const wchar_t* const* enumEn = nullptr;
    int            enumCount    = 0;
    void (*onChanged)(Context& ctx, int newVal) = nullptr;

    static OptionBinding Bool(const wchar_t* sec, const wchar_t* key,
                              const wchar_t* ru, const wchar_t* en,
                              volatile LONG* ptr, bool def,
                              void (*cb)(Context&, int) = nullptr) noexcept {
        OptionBinding b{};
        b.kind = OptionKind::Bool;
        b.iniSection = sec; b.iniKey = key;
        b.labelRu = ru; b.labelEn = en;
        b.valuePtr = ptr; b.defaultVal = def ? 1 : 0;
        b.onChanged = cb;
        return b;
    }

    static OptionBinding IntStep(const wchar_t* sec, const wchar_t* key,
                                 const wchar_t* ru, const wchar_t* en,
                                 volatile LONG* ptr, int def, int minV, int maxV, int stepV,
                                 const wchar_t* uRu = nullptr, const wchar_t* uEn = nullptr,
                                 void (*cb)(Context&, int) = nullptr) noexcept {
        OptionBinding b{};
        b.kind = OptionKind::IntStep;
        b.iniSection = sec; b.iniKey = key;
        b.labelRu = ru; b.labelEn = en;
        b.valuePtr = ptr; b.defaultVal = def;
        b.minVal = minV; b.maxVal = maxV; b.stepVal = stepV > 0 ? stepV : 1;
        b.unitRu = uRu; b.unitEn = uEn;
        b.onChanged = cb;
        return b;
    }

    static OptionBinding Enum(const wchar_t* sec, const wchar_t* key,
                              const wchar_t* ru, const wchar_t* en,
                              volatile LONG* ptr, int def,
                              const wchar_t* const* choicesRu, const wchar_t* const* choicesEn, int count,
                              void (*cb)(Context&, int) = nullptr) noexcept {
        OptionBinding b{};
        b.kind = OptionKind::Enum;
        b.iniSection = sec; b.iniKey = key;
        b.labelRu = ru; b.labelEn = en;
        b.valuePtr = ptr; b.defaultVal = def;
        b.enumRu = choicesRu; b.enumEn = choicesEn; b.enumCount = count;
        b.onChanged = cb;
        return b;
    }

    static OptionBinding Action(const wchar_t* ru, const wchar_t* en,
                                void (*cb)(Context&, int)) noexcept {
        OptionBinding b{};
        b.kind = OptionKind::Action;
        b.labelRu = ru; b.labelEn = en;
        b.onChanged = cb;
        return b;
    }
};

template <size_t N>
struct OptionSet {
    OptionBinding items[N];
    bool          loaded = false;
    wchar_t       bufRu[48] = {};
    wchar_t       bufEn[48] = {};

    void EnsureLoaded(const Context& ctx) {
        if (loaded) return;
        loaded = true;
        for (size_t i = 0; i < N; ++i) {
            auto& b = items[i];
            if (!b.valuePtr || !b.iniKey) continue;
            int v = ctx.ReadIniInt(b.iniSection, b.iniKey, b.defaultVal);
            if (b.kind == OptionKind::Bool) v = v ? 1 : 0;
            else if (b.kind == OptionKind::IntStep) {
                if (v < b.minVal) v = b.minVal;
                if (v > b.maxVal) v = b.maxVal;
            } else if (b.kind == OptionKind::Enum && b.enumCount > 0) {
                if (v < 0 || v >= b.enumCount) v = b.defaultVal;
            }
            InterlockedExchange(b.valuePtr, static_cast<LONG>(v));
        }
    }

    int Count() const noexcept { return static_cast<int>(N); }

    bool Get(const Context& ctx, int idx, EdPluginOption* out) {
        if (!out || idx < 0 || static_cast<size_t>(idx) >= N) return false;
        EnsureLoaded(ctx);
        const auto& b = items[static_cast<size_t>(idx)];
        const bool dimmed = ctx.IsDimmedByMaster();
        const int cur = b.valuePtr ? static_cast<int>(InterlockedCompareExchange(b.valuePtr, 0, 0)) : 0;

        if (b.kind == OptionKind::Bool) {
            *out = { ED_OPT_BOOL, b.labelRu, b.labelEn, cur != 0, nullptr, nullptr, dimmed };
            return true;
        }
        if (b.kind == OptionKind::Action) {
            *out = { ED_OPT_ACTION, b.labelRu, b.labelEn, false, nullptr, nullptr, dimmed };
            return true;
        }
        if (b.kind == OptionKind::Enum && b.enumCount > 0) {
            const int ci = (cur >= 0 && cur < b.enumCount) ? cur : 0;
            const wchar_t* vRu = b.enumRu ? b.enumRu[ci] : L"?";
            const wchar_t* vEn = b.enumEn ? b.enumEn[ci] : vRu;
            *out = { ED_OPT_CHOICE, b.labelRu, b.labelEn, false, vRu, vEn, dimmed };
            return true;
        }
        // IntStep
        swprintf_s(bufRu, L"%d%s", cur, b.unitRu ? b.unitRu : L"");
        swprintf_s(bufEn, L"%d%s", cur, b.unitEn ? b.unitEn : (b.unitRu ? b.unitRu : L""));
        *out = { ED_OPT_CHOICE, b.labelRu, b.labelEn, false, bufRu, bufEn, dimmed };
        return true;
    }

    void Step(Context& ctx, int idx, int dir) {
        if (idx < 0 || static_cast<size_t>(idx) >= N) return;
        EnsureLoaded(ctx);
        auto& b = items[static_cast<size_t>(idx)];
        if (b.kind == OptionKind::Action) {
            if (b.onChanged) b.onChanged(ctx, 0);
            return;
        }
        if (!b.valuePtr) return;
        int v = static_cast<int>(InterlockedCompareExchange(b.valuePtr, 0, 0));
        if (b.kind == OptionKind::Bool) {
            v = v ? 0 : 1;
        } else if (b.kind == OptionKind::IntStep) {
            v += (dir < 0) ? -b.stepVal : b.stepVal;
            if (v < b.minVal) v = b.minVal;
            if (v > b.maxVal) v = b.maxVal;
        } else if (b.kind == OptionKind::Enum && b.enumCount > 0) {
            v = (v + ((dir < 0) ? (b.enumCount - 1) : 1)) % b.enumCount;
        }
        InterlockedExchange(b.valuePtr, static_cast<LONG>(v));
        if (b.iniKey) ctx.WriteIniInt(b.iniSection, b.iniKey, v);
        if (b.onChanged) b.onChanged(ctx, v);
    }
};

using InitFn           = bool(*)(Context& ctx);
using ShutdownFn       = void(*)(Context& ctx);
using EnabledChangedFn = void(*)(Context& ctx, bool enabled);
using GetOptionCountFn = int(*)(Context& ctx);
using GetOptionFn      = bool(*)(Context& ctx, int idx, EdPluginOption* outOpt);
using StepOptionFn     = void(*)(Context& ctx, int idx, int dir);
using SetOptionTextFn  = bool(*)(Context& ctx, int idx, const wchar_t* value);
using OverlayToggledFn = void(*)(Context& ctx, bool open);

namespace detail {

inline bool DispatchQueryInfo(const PluginDescriptor& desc, EdPluginInfo* outInfo) {
    if (!outInfo || !desc.id || desc.id[0] == '\0') return false;
    outInfo->apiVersion     = ED_PLUGIN_API_VERSION;
    outInfo->id             = desc.id;
    outInfo->nameRu         = desc.nameRu ? desc.nameRu : L"Plugin";
    outInfo->nameEn         = desc.nameEn ? desc.nameEn : outInfo->nameRu;
    outInfo->version        = desc.version ? desc.version : "1.0.0";
    outInfo->defaultEnabled = desc.defaultEnabled;
    return true;
}

inline bool DispatchGetDescription(const PluginDescriptor& desc, EdPluginDescription* outDesc) {
    if (!outDesc) return false;
    const wchar_t* ru = (desc.descRu && desc.descRu[0]) ? desc.descRu : nullptr;
    const wchar_t* en = (desc.descEn && desc.descEn[0]) ? desc.descEn : nullptr;
    if (!ru && !en) return false;
    outDesc->descRu = ru ? ru : en;
    outDesc->descEn = en ? en : ru;
    return true;
}

inline bool DispatchInit(Context& ctx, const PluginDescriptor& desc,
                         const EdPluginHostApi* host, bool enabledInitially,
                         InitFn initFn) {
    if (!host || host->apiVersion != ED_PLUGIN_API_VERSION) return false;
    ctx.BindHost(*host, desc, enabledInitially);
    if (!initFn) return true;
    return initFn(ctx);
}

inline void DispatchShutdown(Context& ctx, ShutdownFn shutdownFn) {
    ctx.MarkShutdown();
    if (shutdownFn) shutdownFn(ctx);
}

inline void DispatchSetEnabled(Context& ctx, bool enabled, EnabledChangedFn enabledFn) {
    ctx.SetEnabledFlag(enabled);
    if (enabledFn) enabledFn(ctx, enabled);
}

inline BOOL DispatchDllMain(Context& ctx, const PluginDescriptor& desc,
                            HINSTANCE hinstDLL, DWORD fdwReason) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        ctx.SetSelfModule(hinstDLL);
        ctx.BindDescriptor(desc);
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}

} // namespace detail
} // namespace edsdk

// Generates all C-ABI v2 exports and DllMain for a plugin DLL.
// Pass nullptr for onShutdown or onEnabledChanged if not needed.
#define ED_DEFINE_PLUGIN(desc, onInit, onShutdown, onEnabledChanged)                              \
    extern "C" {                                                                                  \
    __declspec(dllexport) bool EdPlugin_QueryInfo(EdPluginInfo* outInfo) {                        \
        return ::edsdk::detail::DispatchQueryInfo((desc), outInfo);                               \
    }                                                                                             \
    __declspec(dllexport) bool EdPlugin_Init(const EdPluginHostApi* host,                         \
                                             bool enabledInitially) {                             \
        return ::edsdk::detail::DispatchInit(::edsdk::Runtime(), (desc), host,                    \
                                             enabledInitially, (onInit));                         \
    }                                                                                             \
    __declspec(dllexport) void EdPlugin_Shutdown() {                                              \
        ::edsdk::detail::DispatchShutdown(::edsdk::Runtime(), (onShutdown));                      \
    }                                                                                             \
    __declspec(dllexport) void EdPlugin_SetEnabled(bool enabled) {                                \
        ::edsdk::detail::DispatchSetEnabled(::edsdk::Runtime(), enabled, (onEnabledChanged));     \
    }                                                                                             \
    __declspec(dllexport) int EdPlugin_GetHooksInstalled() {                                      \
        return ::edsdk::Runtime().HooksInstalled();                                               \
    }                                                                                             \
    __declspec(dllexport) int EdPlugin_GetHooksTotal() {                                          \
        return (desc).hooksTotal;                                                                 \
    }                                                                                             \
    __declspec(dllexport) bool EdPlugin_GetDescription(EdPluginDescription* outDesc) {            \
        return ::edsdk::detail::DispatchGetDescription((desc), outDesc);                          \
    }                                                                                             \
    }                                                                                             \
    BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {                            \
        return ::edsdk::detail::DispatchDllMain(::edsdk::Runtime(), (desc), hinstDLL, fdwReason); \
    }

// Optional: expose interactive options directly in the F6 side panel.
#define ED_DEFINE_PLUGIN_OPTIONS(getCountFn, getOptFn, stepOptFn)                                 \
    extern "C" {                                                                                  \
    __declspec(dllexport) int EdPlugin_GetOptionCount() {                                         \
        return (getCountFn)(::edsdk::Runtime());                                                  \
    }                                                                                             \
    __declspec(dllexport) bool EdPlugin_GetOption(int idx, EdPluginOption* outOpt) {              \
        return (getOptFn)(::edsdk::Runtime(), idx, outOpt);                                       \
    }                                                                                             \
    __declspec(dllexport) void EdPlugin_StepOption(int idx, int dir) {                            \
        (stepOptFn)(::edsdk::Runtime(), idx, dir);                                                \
    }                                                                                             \
    }

// Optional: expose text-field setter for ED_OPT_TEXT options (used by external launchers).
#define ED_DEFINE_PLUGIN_TEXT_OPTION(setTextFn)                                                   \
    extern "C" {                                                                                  \
    __declspec(dllexport) bool EdPlugin_SetOptionText(int idx, const wchar_t* value) {            \
        return (setTextFn)(::edsdk::Runtime(), idx, value);                                       \
    }                                                                                             \
    }

// Optional: receive instant notification when the F6 overlay opens or closes.
#define ED_DEFINE_PLUGIN_OVERLAY_CALLBACK(onOverlayToggledFn)                                     \
    extern "C" {                                                                                  \
    __declspec(dllexport) void EdPlugin_OnOverlayToggled(bool open) {                             \
        (onOverlayToggledFn)(::edsdk::Runtime(), open);                                           \
    }                                                                                             \
    }

// Optional: declare target EliteDangerous64.exe version (warns in F6/log on mismatch).
#define ED_DEFINE_PLUGIN_TARGET_GAME_VERSION(verStr)                                              \
    extern "C" {                                                                                  \
    __declspec(dllexport) const char* EdPlugin_GetTargetGameVersion() {                           \
        return (verStr);                                                                          \
    }                                                                                             \
    }
