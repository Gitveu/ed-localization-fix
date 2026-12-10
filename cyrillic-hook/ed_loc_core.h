#pragma once
// ============================================================================
// Pure localization core for DINPUT8.dll (ED RU FIX):
//   - LocArena (8-byte aligned bump allocator for Cobra ResourceEntry::data_ptr)
//   - Zero-allocation transparent string_view hash/eq
//   - UTF-8 / JSON object-of-strings parser (BOM, escapes, surrogate pairs)
//   - EDLP v1 binary pack parser
//   - RU/EN language & patch-layer resolution rules
// No Win32 dependencies -> unit-tested directly in test_loc_core.cpp.
// ============================================================================
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edloc {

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
    size_t operator()(const char* s) const noexcept {
        return std::hash<std::string_view>{}(s ? std::string_view(s) : std::string_view{});
    }
};

struct TransparentStrEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept {
        return a == b;
    }
};

using LocPatchMap = std::unordered_map<std::string_view, PatchedText*, TransparentStrHash, TransparentStrEq>;
using RawPatchMap = std::unordered_map<std::string, std::string, TransparentStrHash, TransparentStrEq>;

class LocArena {
public:
    LocArena() = default;
    ~LocArena() {
        for (uint8_t* p : chunks_) free(p);
    }
    LocArena(const LocArena&) = delete;
    LocArena& operator=(const LocArena&) = delete;

    void ReserveHint(size_t bytes) {
        if (chunks_.empty() && bytes > 0) {
            AllocChunk(bytes < 65536 ? 65536 : bytes);
        }
    }

    uint8_t* AllocAligned8(size_t sz) {
        const size_t aligned = (sz + 7u) & ~size_t(7u);
        if (chunks_.empty() || curOffset_ + aligned > curCap_) {
            const size_t nextCap = (aligned > 1048576) ? aligned : 1048576;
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

    size_t ChunkCount() const noexcept { return chunks_.size(); }

private:
    bool AllocChunk(size_t cap) {
        auto* p = static_cast<uint8_t*>(malloc(cap));
        if (!p) return false;
        chunks_.push_back(p);
        curCap_    = cap;
        curOffset_ = 0;
        return true;
    }

    std::vector<uint8_t*> chunks_;
    size_t curCap_    = 0;
    size_t curOffset_ = 0;
};

inline void InsertLocPatch(LocArena& arena, LocPatchMap& map,
                           const char* keyData, size_t keyLen,
                           const char* valData, size_t valLen) {
    if (keyLen == 0) return;
    PatchedText* pt = arena.AllocPatchedText(valData, valLen);
    if (!pt) return;
    const std::string_view sv(keyData, keyLen);
    auto it = map.find(sv);
    if (it != map.end()) {
        it->second = pt; // Override existing key without duplicating key storage
    } else {
        const std::string_view interned = arena.InternKey(keyData, keyLen);
        if (!interned.empty()) {
            map.emplace(interned, pt);
        }
    }
}

inline void AppendUtf8(std::string& out, uint32_t cp) {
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

inline bool ParseHex4(const char* p, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        const char c = p[i];
        uint32_t v = 0;
        if (c >= '0' && c <= '9')      v = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v = 10u + static_cast<uint32_t>(c - 'a');
        else if (c >= 'A' && c <= 'F') v = 10u + static_cast<uint32_t>(c - 'A');
        else return false;
        out = (out << 4) | v;
    }
    return true;
}

inline void SkipWs(const char*& p, const char* end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
}

inline bool ParseJsonString(const char*& p, const char* end, std::string& out) {
    SkipWs(p, end);
    if (p >= end || *p != '"') return false;
    ++p;
    out.clear();
    while (p < end) {
        const char c = *p++;
        if (c == '"') return true;
        if (c == '\\') {
            if (p >= end) return false;
            const char e = *p++;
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

template <typename Fn>
inline size_t ParseJsonStringMap(std::string_view text, Fn&& onPair) {
    const char* p   = text.data();
    const char* end = text.data() + text.size();
    if (text.size() >= 3 &&
        static_cast<uint8_t>(p[0]) == 0xEF &&
        static_cast<uint8_t>(p[1]) == 0xBB &&
        static_cast<uint8_t>(p[2]) == 0xBF) {
        p += 3;
    }
    SkipWs(p, end);
    if (p >= end || *p != '{') return 0;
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
        onPair(key, val);
        ++count;
        SkipWs(p, end);
        if (p < end && *p == ',') { ++p; continue; }
        break;
    }
    return count;
}

// Parses an EDLP v1 binary localization pack into arena + map.
// Header: "EDLP" (4B) + uint32 version==1 (4B) + uint32 count (4B).
// Entry:  uint16 keyLen (2B) + uint32 valLen (4B) + key[keyLen] + val[valLen].
// Returns false if header is invalid; sets outLoaded to parsed entries.
inline bool ParseEdlpBuffer(const uint8_t* data, size_t size,
                            LocArena& arena, LocPatchMap& outMap,
                            size_t* outLoaded = nullptr) {
    if (outLoaded) *outLoaded = 0;
    if (!data || size < 12) return false;
    if (memcmp(data, "EDLP", 4) != 0) return false;
    uint32_t version = 0, count = 0;
    memcpy(&version, data + 4, 4);
    memcpy(&count, data + 8, 4);
    if (version != 1) return false;

    outMap.reserve(outMap.size() + count + 64);
    arena.ReserveHint(size + static_cast<size_t>(count) * 16);

    size_t pos    = 12;
    size_t loaded = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 6 > size) break;
        uint16_t kLen = 0;
        uint32_t vLen = 0;
        memcpy(&kLen, data + pos, 2);
        memcpy(&vLen, data + pos + 2, 4);
        pos += 6;
        if (pos + static_cast<size_t>(kLen) + static_cast<size_t>(vLen) > size) break;
        const char* kPtr = reinterpret_cast<const char*>(data + pos);
        const char* vPtr = reinterpret_cast<const char*>(data + pos + kLen);
        pos += static_cast<size_t>(kLen) + static_cast<size_t>(vLen);
        InsertLocPatch(arena, outMap, kPtr, kLen, vPtr, vLen);
        ++loaded;
    }
    if (outLoaded) *outLoaded = loaded;
    return true;
}

// Pure localization policy evaluation (tested directly in test_loc_core.cpp).
struct LocPolicy {
    bool clientIsRussian = true;  // true=RU client, false=EN/non-RU client
    bool enableLoc       = true;  // :txt patch toggle
    bool enableRaw       = true;  // 3D/raw patch toggle
    bool autoRuOnly      = true;  // disable RU patches on non-RU client unless explicitly switched
    bool uiLangEn        = false; // 0=RU UI, 1=EN UI
    bool uiLangExplicit  = false; // true if user explicitly toggled UI language
};

inline bool IsLocActive(const LocPolicy& p) {
    if (p.uiLangEn) return false;
    if (!p.enableLoc) return false;
    if (p.autoRuOnly && !p.clientIsRussian && !p.uiLangExplicit) return false;
    return true;
}

inline bool IsRawActive(const LocPolicy& p) {
    if (p.uiLangEn) return false;
    if (!p.enableRaw) return false;
    if (p.autoRuOnly && !p.clientIsRussian && !p.uiLangExplicit) return false;
    return true;
}

// Resolves which PatchedText* should override a :txt resource key (nullptr = keep original game text).
inline const PatchedText* ResolveLocOverride(const LocPolicy& p, std::string_view key,
                                             const LocPatchMap& locPatches,
                                             const LocPatchMap& enPack,
                                             const LocPatchMap& ruPack) {
    const bool needEnPack = (p.uiLangEn && p.clientIsRussian);
    const bool needRuPack = (!p.uiLangEn && !p.clientIsRussian);
    const bool active     = IsLocActive(p);

    if (needEnPack) {
        auto it = enPack.find(key);
        return (it != enPack.end()) ? it->second : nullptr;
    }
    if (needRuPack) {
        if (active) {
            auto it = locPatches.find(key);
            if (it != locPatches.end()) return it->second;
        }
        auto it = ruPack.find(key);
        return (it != ruPack.end()) ? it->second : nullptr;
    }
    if (!p.uiLangEn && active) {
        auto it = locPatches.find(key);
        return (it != locPatches.end()) ? it->second : nullptr;
    }
    return nullptr;
}

inline bool ParsePluginConfigLine(std::string_view line, std::string& outId, bool& outEnabled) {
    if (line.size() < 9 || line.compare(0, 7, "plugin_") != 0) return false;
    const size_t eq = line.find('=', 7);
    if (eq == std::string_view::npos || eq <= 7) return false;
    outId.assign(line.substr(7, eq - 7));
    outEnabled = (atoi(std::string(line.substr(eq + 1)).c_str()) != 0);
    return true;
}

// Extracts the single inner text span from simple Scaleform HTML (e.g.
// "<p align=\"center\"><font ...>RIGS</font></p>"). Returns true iff the input
// contains at least one valid <...> tag and exactly one non-whitespace text run.
template <typename CharT>
inline bool ExtractSingleHtmlTextSpanT(std::basic_string_view<CharT> html, size_t& outStart, size_t& outLen) {
    bool hasTag  = false;
    bool hasText = false;
    size_t i = 0;
    const size_t n = html.size();
    while (i < n) {
        if (html[i] == static_cast<CharT>('<')) {
            const size_t close = html.find(static_cast<CharT>('>'), i + 1);
            if (close == std::basic_string_view<CharT>::npos) return false;
            hasTag = true;
            i = close + 1;
        } else {
            const size_t start = i;
            while (i < n && html[i] != static_cast<CharT>('<')) ++i;
            bool nonWs = false;
            for (size_t k = start; k < i; ++k) {
                const CharT c = html[k];
                if (c != static_cast<CharT>(' ') && c != static_cast<CharT>('\t') &&
                    c != static_cast<CharT>('\r') && c != static_cast<CharT>('\n')) {
                    nonWs = true;
                    break;
                }
            }
            if (nonWs) {
                if (hasText) return false;
                hasText  = true;
                outStart = start;
                outLen   = i - start;
            }
        }
    }
    return hasTag && hasText;
}

inline bool ExtractSingleHtmlTextSpan(std::string_view html, size_t& outStart, size_t& outLen) {
    return ExtractSingleHtmlTextSpanT<char>(html, outStart, outLen);
}

inline bool ExtractSingleHtmlTextSpanW(std::wstring_view html, size_t& outStart, size_t& outLen) {
    return ExtractSingleHtmlTextSpanT<wchar_t>(html, outStart, outLen);
}

} // namespace edloc
