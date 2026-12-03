#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace edutil {

struct TextSection {
    uint8_t* start = nullptr;
    size_t   size  = 0;
};

inline TextSection GetTextSection(HMODULE mod) {
    TextSection res{};
    if (!mod) return res;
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

inline uint8_t* FindPattern(const TextSection& ts, const int16_t* pat, size_t patLen) {
    if (!ts.start || ts.size < patLen || patLen < 3) return nullptr;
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

template <size_t N>
inline uint8_t* FindPattern(const TextSection& ts, const int16_t (&pat)[N]) {
    return FindPattern(ts, pat, N);
}

// Finds all occurrences of `pat` in `ts`, invoking `onHit(uint8_t* addr)`.
// If `onHit` returns false, scanning stops immediately. Returns total hits visited.
template <typename Fn>
inline size_t FindPatternAll(const TextSection& ts, const int16_t* pat, size_t patLen, Fn&& onHit) {
    if (!ts.start || ts.size < patLen || patLen < 3) return 0;
    size_t count = 0;
    uint8_t* cur = ts.start;
    uint8_t* end = ts.start + ts.size;
    while (cur < end) {
        TextSection rem{ cur, static_cast<size_t>(end - cur) };
        uint8_t* hit = FindPattern(rem, pat, patLen);
        if (!hit) break;
        ++count;
        if (!onHit(hit)) break;
        cur = hit + 1;
    }
    return count;
}

template <size_t N, typename Fn>
inline size_t FindPatternAll(const TextSection& ts, const int16_t (&pat)[N], Fn&& onHit) {
    return FindPatternAll(ts, pat, N, onHit);
}

// Safe byte prefix check (e.g. validating a VTable slot prologue before hooking).
inline bool MatchBytes(const void* addr, const uint8_t* expected, size_t len) {
    if (!addr || !expected || len == 0) return false;
    return memcmp(addr, expected, len) == 0;
}

template <size_t N>
inline bool MatchBytes(const void* addr, const uint8_t (&expected)[N]) {
    return MatchBytes(addr, expected, N);
}

// Resolves `E8 <rel32>` CALL or `E9 <rel32>` JMP target at `instrAddr`.
inline uint8_t* ResolveRel32Call(uint8_t* instrAddr) {
    if (!instrAddr || (instrAddr[0] != 0xE8 && instrAddr[0] != 0xE9)) return nullptr;
    int32_t rel = 0;
    memcpy(&rel, instrAddr + 1, 4);
    return instrAddr + 5 + rel;
}

// Resolves RIP-relative operand where `dispAddr` points to the 4-byte displacement
// and `nextInstrAddr` points to the byte immediately after the instruction.
inline uint8_t* ResolveRipRel(uint8_t* dispAddr, uint8_t* nextInstrAddr) {
    if (!dispAddr || !nextInstrAddr) return nullptr;
    int32_t disp = 0;
    memcpy(&disp, dispAddr, 4);
    return nextInstrAddr + disp;
}

inline void WriteAbsJmp(uint8_t* dst, void* target) {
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
    uint8_t* target        = nullptr;
    uint8_t* trampoline    = nullptr;
    uint8_t  origBytes[24] = {};
    size_t   patchLen      = 15;
    LONG     restored      = 1;

    bool Install(uint8_t* targetAddr, void* hookFn, size_t len) {
        if (!targetAddr || !hookFn || len < 14 || len > sizeof(origBytes)) return false;
        target   = targetAddr;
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
        for (size_t i = 14; i < patchLen; ++i) target[i] = 0x90;

        VirtualProtect(target, patchLen, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), target, patchLen);
        restored = 0;
        return true;
    }

    template <typename Fn>
    Fn Orig() const noexcept {
        return reinterpret_cast<Fn>(trampoline);
    }

    void Restore() {
        if (!target || InterlockedExchange(&restored, 1) != 0) return;
        DWORD oldProt = 0;
        if (VirtualProtect(target, patchLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            memcpy(target, origBytes, patchLen);
            VirtualProtect(target, patchLen, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), target, patchLen);
        }
        if (trampoline) {
            VirtualFree(trampoline, 0, MEM_RELEASE);
            trampoline = nullptr;
        }
    }
};

inline bool PatchVTableSlot(void** vt, size_t index, void* newFn, void** outOrig = nullptr) {
    if (!vt || !newFn) return false;
    DWORD oldProt = 0;
    if (!VirtualProtect(&vt[index], sizeof(void*), PAGE_READWRITE, &oldProt))
        return false;
    void* prev = InterlockedExchangePointer(&vt[index], newFn);
    if (outOrig) *outOrig = prev;
    VirtualProtect(&vt[index], sizeof(void*), oldProt, &oldProt);
    return true;
}

struct VTableHook {
    void** vtable   = nullptr;
    size_t index    = 0;
    void*  origFn   = nullptr;
    LONG   restored = 1;

    bool Install(void** vt, size_t slotIndex, void* hookFn) {
        if (!vt || !hookFn) return false;
        void* prev = nullptr;
        if (!PatchVTableSlot(vt, slotIndex, hookFn, &prev)) return false;
        vtable   = vt;
        index    = slotIndex;
        origFn   = prev;
        restored = 0;
        return true;
    }

    template <typename Fn>
    Fn Orig() const noexcept {
        return reinterpret_cast<Fn>(origFn);
    }

    void Restore() {
        if (!vtable || !origFn || InterlockedExchange(&restored, 1) != 0) return;
        PatchVTableSlot(vtable, index, origFn, nullptr);
        vtable = nullptr;
    }
};

inline bool GetSiblingPath(HMODULE mod, const wchar_t* filename, wchar_t outPath[MAX_PATH]) {
    if (!GetModuleFileNameW(mod, outPath, MAX_PATH)) return false;
    wchar_t* slash = wcsrchr(outPath, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - outPath), filename);
    return true;
}

inline bool IsOurProcessForeground() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

inline void FillBox(HDC hdc, int l, int t, int r, int b, COLORREF col) {
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(col);
    FillRect(hdc, &rc, br);
    DeleteObject(br);
}

inline int ClampAlpha(int a) {
    if (a < 51)  return 51;  // 20%
    if (a > 255) return 255; // 100%
    return a;
}

inline int AlphaToPct(int a) {
    const int p = (ClampAlpha(a) * 100 + 127) / 255;
    return ((p + 2) / 5) * 5; // snap display to nearest 5%
}

inline int StepAlpha(int curAlpha, int deltaPct) {
    int pct = AlphaToPct(curAlpha) + deltaPct;
    if (pct < 20)  pct = 20;
    if (pct > 100) pct = 100;
    return ClampAlpha((pct * 255 + 50) / 100);
}

// Clamps a window rectangle (x, y, w, h) inside the nearest monitor's work area.
// Returns true if coordinates were adjusted.
inline bool ClampRectToMonitor(int& x, int& y, int w, int h) {
    POINT pt = { x + w / 2, y + h / 2 };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return false;
    const RECT& wa = mi.rcWork;
    int nx = x;
    int ny = y;
    if (nx + w > wa.right)  nx = wa.right - w;
    if (ny + h > wa.bottom) ny = wa.bottom - h;
    if (nx < wa.left)       nx = wa.left;
    if (ny < wa.top)        ny = wa.top;
    if (nx != x || ny != y) {
        x = nx;
        y = ny;
        return true;
    }
    return false;
}

} // namespace edutil
