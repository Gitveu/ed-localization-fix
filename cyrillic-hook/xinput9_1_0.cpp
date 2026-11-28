#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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

static void LogMsg(const char* fmt, ...) {
    wchar_t path[MAX_PATH] = {};
    if (!GetSiblingPath(L"ed_cyrillic_font.log", path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a") == 0 && f) {
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fprintf(f, "\n");
        fclose(f);
    }
}

// ============================================================================
// Arena allocator + C++20 zero-allocation transparent lookup maps
// Supports both tiny JSON patches and full 178k+ string binary packs
// ============================================================================
struct PatchedText {
    uint32_t len;
    char     utf8[1]; // flexible tail
};

struct TransparentStrHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

struct TransparentStrEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept {
        return a == b;
    }
};

class LocArena {
public:
    void ReserveHint(size_t bytes) {
        if (chunks_.empty() && bytes > 0) {
            AllocChunk(bytes < 65536 ? 65536 : bytes);
        }
    }

    uint8_t* AllocAligned8(size_t sz) {
        size_t aligned = (sz + 7u) & ~size_t(7u);
        if (chunks_.empty() || curOffset_ + aligned > curCap_) {
            size_t nextCap = (aligned > 1048576) ? aligned : 1048576;
            if (!AllocChunk(nextCap)) return nullptr;
        }
        uint8_t* ptr = chunks_.back() + curOffset_;
        curOffset_ += aligned;
        return ptr;
    }

    std::string_view InternKey(const char* data, size_t len) {
        uint8_t* mem = AllocAligned8(len + 1);
        if (!mem) return {};
        if (len > 0) memcpy(mem, data, len);
        mem[len] = '\0';
        return std::string_view(reinterpret_cast<const char*>(mem), len);
    }

    PatchedText* AllocPatchedText(const char* data, size_t len) {
        // 8-byte aligned -> low 2 bits are always 00 (required by Cobra ResourceEntry::data_ptr)
        uint8_t* mem = AllocAligned8(sizeof(uint32_t) + len + 1);
        if (!mem) return nullptr;
        auto* pt = reinterpret_cast<PatchedText*>(mem);
        pt->len = static_cast<uint32_t>(len);
        if (len > 0) memcpy(pt->utf8, data, len);
        pt->utf8[len] = '\0';
        return pt;
    }

private:
    bool AllocChunk(size_t cap) {
        auto* p = static_cast<uint8_t*>(malloc(cap));
        if (!p) return false;
        chunks_.push_back(p);
        curCap_ = cap;
        curOffset_ = 0;
        return true;
    }

    std::vector<uint8_t*> chunks_;
    size_t curCap_ = 0;
    size_t curOffset_ = 0;
};

static LocArena g_LocArena;
static std::unordered_map<std::string_view, PatchedText*, TransparentStrHash, TransparentStrEq> g_LocPatches;
static std::unordered_map<std::string, std::string, TransparentStrHash, TransparentStrEq>       g_RawPatches;

static void SkipWs(const char*& p, const char* end);
static bool ParseJsonString(const char*& p, const char* end, std::string& out);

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

    const char* p   = buf.data();
    const char* end = buf.data() + buf.size();
    if (buf.size() >= 3 && static_cast<uint8_t>(p[0]) == 0xEF &&
        static_cast<uint8_t>(p[1]) == 0xBB && static_cast<uint8_t>(p[2]) == 0xBF) {
        p += 3;
    }

    SkipWs(p, end);
    if (p >= end || *p != '{') return;
    ++p;

    size_t count = 0;
    std::string key, val;
    while (p < end) {
        SkipWs(p, end);
        if (p < end && *p == '}') break;
        if (!ParseJsonString(p, end, key)) break;
        SkipWs(p, end);
        if (p >= end || *p != ':') break;
        ++p;
        if (!ParseJsonString(p, end, val)) break;
        g_RawPatches[key] = val;
        ++count;
        SkipWs(p, end);
        if (p < end && *p == ',') { ++p; continue; }
        break;
    }
    LogMsg("[raw] Loaded %zu exact-match overrides from ed_raw_patch.json", count);
}

static void InsertLocPatch(const char* keyData, size_t keyLen, const char* valData, size_t valLen) {
    if (keyLen == 0) return;
    auto* pt = g_LocArena.AllocPatchedText(valData, valLen);
    if (!pt) return;
    std::string_view sv(keyData, keyLen);
    auto it = g_LocPatches.find(sv);
    if (it != g_LocPatches.end()) {
        it->second = pt; // Override existing key without duplicating key storage
    } else {
        std::string_view interned = g_LocArena.InternKey(keyData, keyLen);
        if (!interned.empty()) {
            g_LocPatches.emplace(interned, pt);
        }
    }
}

static void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

static bool ParseHex4(const char* p, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        uint32_t v = 0;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
        else return false;
        out = (out << 4) | v;
    }
    return true;
}

static void SkipWs(const char*& p, const char* end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
}

static bool ParseJsonString(const char*& p, const char* end, std::string& out) {
    SkipWs(p, end);
    if (p >= end || *p != '"') return false;
    ++p;
    out.clear();
    while (p < end) {
        char c = *p++;
        if (c == '"') return true;
        if (c == '\\') {
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > end) return false;
                    uint32_t cp = 0;
                    if (!ParseHex4(p, cp)) return false;
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                        uint32_t low = 0;
                        if (ParseHex4(p + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
                            p += 6;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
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

    // Header: "EDLP" + uint32 version (1) + uint32 count
    if (memcmp(buf.data(), "EDLP", 4) != 0) return false;
    uint32_t version = 0, count = 0;
    memcpy(&version, buf.data() + 4, 4);
    memcpy(&count, buf.data() + 8, 4);
    if (version != 1) return false;

    g_LocPatches.reserve(g_LocPatches.size() + count + 64);
    g_LocArena.ReserveHint(buf.size() + static_cast<size_t>(count) * 16);

    size_t pos = 12;
    size_t loaded = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 6 > buf.size()) break;
        uint16_t kLen = 0;
        uint32_t vLen = 0;
        memcpy(&kLen, buf.data() + pos, 2);
        memcpy(&vLen, buf.data() + pos + 2, 4);
        pos += 6;
        if (pos + kLen + vLen > buf.size()) break;
        const char* kPtr = reinterpret_cast<const char*>(buf.data() + pos);
        const char* vPtr = reinterpret_cast<const char*>(buf.data() + pos + kLen);
        pos += static_cast<size_t>(kLen) + static_cast<size_t>(vLen);
        InsertLocPatch(kPtr, kLen, vPtr, vLen);
        ++loaded;
    }

    LogMsg("[loc] Loaded %zu patched strings from binary pack %ls", loaded, filename);
    return true;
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

    const char* p   = buf.data();
    const char* end = buf.data() + buf.size();
    // Skip optional UTF-8 BOM
    if (buf.size() >= 3 && static_cast<uint8_t>(p[0]) == 0xEF &&
        static_cast<uint8_t>(p[1]) == 0xBB && static_cast<uint8_t>(p[2]) == 0xBF) {
        p += 3;
    }

    SkipWs(p, end);
    if (p >= end || *p != '{') {
        LogMsg("[loc] %ls: expected '{' at root.", filename);
        return false;
    }
    ++p;

    // Pre-size map & arena for large JSON files (avoids rehashes & heap fragmentation)
    if (buf.size() > 65536) {
        g_LocPatches.reserve(g_LocPatches.size() + buf.size() / 80 + 64);
        g_LocArena.ReserveHint(buf.size());
    }

    size_t count = 0;
    std::string key, val;
    while (p < end) {
        SkipWs(p, end);
        if (p < end && *p == '}') break;
        if (!ParseJsonString(p, end, key)) {
            LogMsg("[loc] %ls: parse error reading key after %zu entries.", filename, count);
            break;
        }
        SkipWs(p, end);
        if (p >= end || *p != ':') {
            LogMsg("[loc] %ls: expected ':' after key '%s'.", filename, key.c_str());
            break;
        }
        ++p;
        if (!ParseJsonString(p, end, val)) {
            LogMsg("[loc] %ls: parse error reading value for '%s'.", filename, key.c_str());
            break;
        }

        // Normalize key to lowercase (matches Cobra OVL resource keys)
        for (char& ch : key) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 0x20);
        }
        InsertLocPatch(key.data(), key.size(), val.data(), val.size());
        ++count;

        SkipWs(p, end);
        if (p < end && *p == ',') {
            ++p;
            continue;
        }
        if (p < end && *p == '}') break;
        break;
    }
    LogMsg("[loc] Loaded %zu patched strings from %ls", count, filename);
    return true;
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
    LogMsg("[font] RegisterScaleformLanguageData: orig lib=%s (libs=%u, maps=%u) -> fonts_cyrillic / Hypatia Sans Pro",
           origLib,
           orig ? orig->num_font_libs : 0,
           orig ? orig->num_font_maps : 0);

    g_OrigRegister(&g_CyrillicLangData);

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
        cnt < 50 || cnt > 124) {
        InterlockedExchange(&g_TextMeshTablesPatched, 0);
        return;
    }

    if (g_CharToCellTable[0xCB] == 0xFF) {
        g_CharToCellTable[0xCB] = 85; // Row 10, Col 5 ('Ь')
    }
    g_Utf8ToByteTable[cnt]     = { 0xD0AC, 0xCB, 0 }; // 'Ь'
    g_Utf8ToByteTable[cnt + 1] = { 0xD18C, 0xCB, 0 }; // 'ь'
    *countPtr = cnt + 2;

    LogMsg("[textmesh] Patched UTF-8->byte (%u->%u) and char->cell (0xCB->85) for 'Ь'/'ь'",
           cnt, cnt + 2);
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

    // Tune overly wide Cyrillic left-pad kerning (all glyphs are right-aligned in 128x128 cells)
    for (uint32_t i = 0; i < origCount; ++i) {
        const char* u = g_PatchedKerning[i].utf8;
        if (!u) continue;
        if (strcmp(u, "\xD0\x91") == 0) { // Б (leftPad=70, was -0.10)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.24f;
        } else if (strcmp(u, "\xD0\x97") == 0) { // З (leftPad=67, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.23f;
        } else if (strcmp(u, "\xD0\x9A") == 0) { // К (leftPad=68, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.24f;
        } else if (strcmp(u, "\xD0\xA7") == 0) { // Ч (leftPad=64, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.22f;
        } else if (strcmp(u, "\xD0\xAD") == 0) { // Э (leftPad=63, was -0.15)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.21f;
        } else if (strcmp(u, "\xD0\xAF") == 0) { // Я (leftPad=63, was -0.18)
            g_PatchedKerning[i].left = g_PatchedKerning[i].right = -0.21f;
        }
    }

    // Append missing 'П' (leftPad=57) and 'Ь' (leftPad=70)
    g_PatchedKerning[origCount]     = { "\xD0\x9F", -0.17f, -0.17f }; // П
    g_PatchedKerning[origCount + 1] = { "\xD0\xAC", -0.24f, -0.24f }; // Ь

    res->entries    = g_PatchedKerning;
    res->entryCount = origCount + 2;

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

static uint8_t Bc4BlockMaxPixel(const uint8_t* blk) {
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
    uint8_t mx = 0;
    for (int i = 0; i < 16; ++i) {
        uint8_t v = pal[(bits >> (i * 3)) & 7];
        if (v > mx) mx = v;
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
        uint8_t* tmpBufs[5] = {};
        memcpy(modInit, pInit, pDesc->MipLevels * sizeof(D3D11_SUBRES_DATA_MIN));

        const uint32_t mipsToPatch = (pDesc->MipLevels < 5) ? pDesc->MipLevels : 5;
        for (uint32_t m = 0; m < mipsToPatch; ++m) {
            if (!pInit[m].pSysMem) continue;
            const uint32_t bh = (2048u >> m) / 4u;
            const uint32_t pitch = pInit[m].SysMemPitch;
            const size_t sz = static_cast<size_t>(bh) * pitch;
            auto* buf = static_cast<uint8_t*>(malloc(sz));
            if (!buf) continue;
            memcpy(buf, pInit[m].pSysMem, sz);

            const uint32_t cb      = 32u >> m;
            const uint32_t src_bx0 = 1u * cb;
            const uint32_t dst_bx0 = 5u * cb;
            const uint32_t by0     = 10u * cb;
            const uint32_t xStart  = 12u >> m;
            const uint32_t xEnd    = 27u >> m;
            const uint32_t xShift  = (m == 0) ? 5u : (m == 1) ? 2u : 1u;

            for (uint32_t by = 0; by < cb; ++by) {
                uint8_t* row = buf + static_cast<size_t>(by0 + by) * pitch;
                for (uint32_t bx = xStart; bx < xEnd; ++bx) {
                    const uint32_t dstBx = bx + xShift;
                    if (dstBx < cb) {
                        memcpy(row + (dst_bx0 + dstBx) * 8,
                               row + (src_bx0 + bx) * 8, 8);
                    }
                }
            }
            tmpBufs[m] = buf;
            modInit[m].pSysMem = buf;
        }

        HRESULT hr = g_OrigCreateTexture2D(pDev, pDesc, modInit, ppTex);
        for (uint32_t m = 0; m < 5; ++m) {
            if (tmpBufs[m]) free(tmpBufs[m]);
        }
        LogMsg("[textmesh] Patched 1024x2048 BC4_UNORM font atlas: injected 'Ь' into cell 85 (mips=%u, hr=0x%08X)",
               mipsToPatch, static_cast<uint32_t>(hr));
        return hr;
    }

    return g_OrigCreateTexture2D(pDev, pDesc, pInit, ppTex);
}

static HRESULT WINAPI Hook_D3D11CreateDevice(
    void* pAdapter, uint32_t DriverType, HMODULE Software, uint32_t Flags,
    const uint32_t* pFeatureLevels, uint32_t FeatureLevels, uint32_t SDKVersion,
    void** ppDevice, uint32_t* pFeatureLevel, void** ppImmediateContext) {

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

    // Intercept DefaultExtendedCharacterSet:kerning
    if (n == 35 && memcmp(c, "DefaultExtendedCharacterSet:kerning", 35) == 0) {
        PatchKerningResourceIfNeeded(entry);
        return entry;
    }

    // Fast-path: only touch resources ending with ":txt" (case-insensitive)
    if (g_LocPatches.empty() ||
        c[n - 4] != ':' ||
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

    auto it = g_LocPatches.find(std::string_view(keyBuf, keyLen));
    if (it != g_LocPatches.end()) {
        uint64_t newPtr = reinterpret_cast<uint64_t>(it->second);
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

    if (fontName && fontName[0] &&
        _stricmp(fontName, "Hypatia Sans Pro") != 0 &&
        !IsIconOrSymbolFont(fontName)) {
        effectiveName = "Hypatia Sans Pro";
        redirected = true;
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
                   redirected ? "Hypatia Sans Pro" : "(orig)", actualName);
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
static void* volatile        g_HypatiaFontObj  = nullptr;

static void* __fastcall Hook_AddFontDataResource(
    void* loadProc, void* outHandle, uint32_t* fontId, void* pFont) {

    const char* name = nullptr;
    if (pFont) {
        using GetNameFn = const char*(__fastcall*)(void*);
        auto vtbl = *reinterpret_cast<void***>(pFont);
        if (vtbl && vtbl[1]) {
            name = reinterpret_cast<GetNameFn>(vtbl[1])(pFont);
        }
    }

    if (name && name[0]) {
        if (_stricmp(name, "Hypatia Sans Pro") == 0 && !g_HypatiaFontObj) {
            InterlockedIncrement(reinterpret_cast<volatile LONG*>(
                reinterpret_cast<uint8_t*>(pFont) + 8));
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

    if (val && (val->Flags & 0x1F) == 0x0C && val->VStr &&
        val->VStr->pData && val->VStr->Size > 0 && val->VStr->Size < 512) {
        auto it = g_RawPatches.find(std::string_view(val->VStr->pData, val->VStr->Size));
        if (it != g_RawPatches.end()) {
            ASStringNode fakeNode{};
            fakeNode.pData     = it->second.c_str();
            fakeNode.pManager  = val->VStr->pManager;
            fakeNode.pLower    = nullptr;
            fakeNode.RefCount  = 0x40000000; // never freed by Scaleform
            fakeNode.HashFlags = 0;
            fakeNode.Size      = static_cast<uint32_t>(it->second.size());

            AS3Value fakeVal = *val;
            fakeVal.VStr     = &fakeNode;
            origFn(a1, a2, a3, a4, a5, &fakeVal);
            return;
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
// Initialization
// ============================================================================
static bool IsEliteDangerousProcess() {
    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return false;
    const wchar_t* name = wcsrchr(exePath, L'\\');
    name = name ? (name + 1) : exePath;
    return _wcsicmp(name, L"EliteDangerous64.exe") == 0;
}

static void InstallHooks() {
    if (!IsEliteDangerousProcess()) return;

    HMODULE exeMod = GetModuleHandleW(nullptr);
    if (!exeMod) return;
    TextSection ts = GetTextSection(exeMod);
    if (!ts.start) return;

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
                LogMsg("[loc] Hook installed at %p (%zu txt patches active)", addr, g_LocPatches.size());
            }
        } else {
            LogMsg("[loc] OverlayResourceDomain::Find pattern not found; loc/kerning hook skipped.");
        }
    }

    // 4. Load ed_raw_patch.json (if present) and install Scaleform TextField setter hooks
    LoadRawPatchJson();
    if (!g_RawPatches.empty()) {
        uint8_t* textSetAddr = nullptr;
        uint8_t* htmlSetAddr = nullptr;
        FindTextFieldSettersInRdata(exeMod, textSetAddr, htmlSetAddr);
        // Both thunks start with: 48 83 EC 48 48 8B 4C 24 78 4D 8B 50 10 48 89 54 24 20 (18 bytes)
        if (textSetAddr && textSetAddr[0] == 0x48 && textSetAddr[1] == 0x83 && textSetAddr[2] == 0xEC) {
            if (g_TextSetDetour.Install(textSetAddr, reinterpret_cast<void*>(&Hook_TextSet), 18)) {
                g_OrigTextSet = reinterpret_cast<TextFieldSetterFn>(g_TextSetDetour.trampoline);
                LogMsg("[raw] TextField::textSet hook installed at %p", textSetAddr);
            }
        }
        if (htmlSetAddr && htmlSetAddr[0] == 0x48 && htmlSetAddr[1] == 0x83 && htmlSetAddr[2] == 0xEC) {
            if (g_HtmlTextSetDetour.Install(htmlSetAddr, reinterpret_cast<void*>(&Hook_HtmlTextSet), 18)) {
                g_OrigHtmlTextSet = reinterpret_cast<TextFieldSetterFn>(g_HtmlTextSetDetour.trampoline);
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
            LogMsg("[textmesh] Hooked d3d11.dll!D3D11CreateDevice IAT (orig=%p)", origD3D11);
        } else {
            LogMsg("[textmesh] Warning: D3D11CreateDevice IAT entry not found.");
        }
    }
}

// ============================================================================
// Lazy passthrough to real C:\Windows\System32\XINPUT9_1_0.dll
// ============================================================================
using FnXInputGetState = DWORD(WINAPI*)(DWORD, void*);
using FnXInputSetState = DWORD(WINAPI*)(DWORD, void*);
using FnXInputGetCapabilities = DWORD(WINAPI*)(DWORD, DWORD, void*);
using FnXInputGetDSoundAudioDeviceGuids = DWORD(WINAPI*)(DWORD, void*, void*);

static INIT_ONCE g_RealInitOnce = INIT_ONCE_STATIC_INIT;
static HMODULE   g_RealXInput   = nullptr;
static FnXInputGetState                  pXInputGetState = nullptr;
static FnXInputSetState                  pXInputSetState = nullptr;
static FnXInputGetCapabilities           pXInputGetCapabilities = nullptr;
static FnXInputGetDSoundAudioDeviceGuids pXInputGetDSoundAudioDeviceGuids = nullptr;

static BOOL CALLBACK LoadRealXInput(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sysDir[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 20) {
        wcscat_s(sysDir, L"\\XINPUT9_1_0.dll");
        g_RealXInput = LoadLibraryW(sysDir);
        if (g_RealXInput) {
            pXInputGetState = reinterpret_cast<FnXInputGetState>(
                GetProcAddress(g_RealXInput, "XInputGetState"));
            pXInputSetState = reinterpret_cast<FnXInputSetState>(
                GetProcAddress(g_RealXInput, "XInputSetState"));
            pXInputGetCapabilities = reinterpret_cast<FnXInputGetCapabilities>(
                GetProcAddress(g_RealXInput, "XInputGetCapabilities"));
            pXInputGetDSoundAudioDeviceGuids = reinterpret_cast<FnXInputGetDSoundAudioDeviceGuids>(
                GetProcAddress(g_RealXInput, "XInputGetDSoundAudioDeviceGuids"));
        }
    }
    return TRUE;
}

static void EnsureRealXInput() {
    InitOnceExecuteOnce(&g_RealInitOnce, LoadRealXInput, nullptr, nullptr);
}

extern "C" {

DWORD WINAPI Proxy_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, void* pCapabilities) {
    EnsureRealXInput();
    return pXInputGetCapabilities ? pXInputGetCapabilities(dwUserIndex, dwFlags, pCapabilities) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetDSoundAudioDeviceGuids(DWORD dwUserIndex, void* pDSoundRenderGuid, void* pDSoundCaptureGuid) {
    EnsureRealXInput();
    return pXInputGetDSoundAudioDeviceGuids ? pXInputGetDSoundAudioDeviceGuids(dwUserIndex, pDSoundRenderGuid, pDSoundCaptureGuid) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetState(DWORD dwUserIndex, void* pState) {
    EnsureRealXInput();
    return pXInputGetState ? pXInputGetState(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputSetState(DWORD dwUserIndex, void* pVibration) {
    EnsureRealXInput();
    return pXInputSetState ? pXInputSetState(dwUserIndex, pVibration) : ERROR_DEVICE_NOT_CONNECTED;
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_SelfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InstallHooks();
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        g_FontDetour.Restore();
        g_CreateFontDetour.Restore();
        g_AddFontDataDetour.Restore();
        g_LocDetour.Restore();
        g_TextSetDetour.Restore();
        g_HtmlTextSetDetour.Restore();
    }
    return TRUE;
}
