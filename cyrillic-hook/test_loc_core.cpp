// Unit tests for ed_loc_core.h (LocArena, JSON/UTF-8 parser, EDLP v1 binary
// pack parser, RU/EN policy & override resolution, plugin INI line parsing).
// Build & run: cl /std:c++20 /utf-8 /O2 /EHsc /W4 test_loc_core.cpp && test_loc_core.exe
#include "ed_loc_core.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace edloc;

static int g_Pass = 0, g_Fail = 0;

#define CHECK(expr) do {                                                        \
    if (expr) { ++g_Pass; }                                                     \
    else { ++g_Fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); } \
} while (0)

static std::vector<uint8_t> BuildEdlp(const std::vector<std::pair<std::string, std::string>>& items,
                                      uint32_t version = 1) {
    std::vector<uint8_t> buf;
    buf.insert(buf.end(), { 'E', 'D', 'L', 'P' });
    const uint32_t cnt = static_cast<uint32_t>(items.size());
    auto pushU32 = [&](uint32_t v) {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(&v);
        buf.insert(buf.end(), b, b + 4);
    };
    auto pushU16 = [&](uint16_t v) {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(&v);
        buf.insert(buf.end(), b, b + 2);
    };
    pushU32(version);
    pushU32(cnt);
    for (const auto& kv : items) {
        pushU16(static_cast<uint16_t>(kv.first.size()));
        pushU32(static_cast<uint32_t>(kv.second.size()));
        buf.insert(buf.end(), kv.first.begin(), kv.first.end());
        buf.insert(buf.end(), kv.second.begin(), kv.second.end());
    }
    return buf;
}

static bool ReadFileBytes(const char* path, std::vector<uint8_t>& out) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return false; }
    out.resize(static_cast<size_t>(sz));
    const size_t rd = fread(out.data(), 1, out.size(), f);
    fclose(f);
    return rd == out.size();
}

static void TestArenaAndAlignment() {
    LocArena arena;
    LocPatchMap map;

    InsertLocPatch(arena, map, "key_a", 5, "Привет", strlen("Привет"));
    InsertLocPatch(arena, map, "key_b", 5, "Мир", strlen("Мир"));
    InsertLocPatch(arena, map, "", 0, "ignored", 7);

    CHECK(map.size() == 2);
    auto itA = map.find(std::string_view("key_a"));
    CHECK(itA != map.end());
    // Cobra ResourceEntry::data_ptr requires low 2 bits == 0 (8-byte alignment)
    CHECK((reinterpret_cast<uintptr_t>(itA->second) & 7u) == 0);
    CHECK(itA->second->len == strlen("Привет"));
    CHECK(std::string_view(itA->second->utf8, itA->second->len) == "Привет");
    CHECK(itA->second->utf8[itA->second->len] == '\0');

    // Override existing key keeps map size unchanged and updates value
    const char* oldKeyPtr = itA->first.data();
    InsertLocPatch(arena, map, "key_a", 5, "Новый", strlen("Новый"));
    CHECK(map.size() == 2);
    auto itA2 = map.find(std::string_view("key_a"));
    CHECK(itA2->first.data() == oldKeyPtr);
    CHECK(std::string_view(itA2->second->utf8, itA2->second->len) == "Новый");

    // Multi-chunk growth (>1 MB) stays 8-byte aligned
    std::string bigVal(200000, 'x');
    for (int i = 0; i < 8; ++i) {
        std::string k = "big_" + std::to_string(i);
        InsertLocPatch(arena, map, k.data(), k.size(), bigVal.data(), bigVal.size());
        auto it = map.find(std::string_view(k));
        CHECK(it != map.end() && (reinterpret_cast<uintptr_t>(it->second) & 7u) == 0);
    }
    CHECK(arena.ChunkCount() >= 2);
}

static void TestJsonParser() {
    // UTF-8 BOM, escapes, BMP unicode, surrogate pair (rocket U+1F680)
    const std::string json =
        "\xEF\xBB\xBF"
        "{\n"
        "  \"simple\": \"Hello\\nWorld\\t\\\"quoted\\\"\\\\\\/\",\n"
        "  \"cyr\": \"\\u041f\\u0440\\u0438\\u0432\\u0435\\u0442\",\n"
        "  \"emoji\": \"\\uD83D\\uDE80\",\n"
        "  \"empty\": \"\"\n"
        "}";
    RawPatchMap out;
    const size_t n = ParseJsonStringMap(json, [&](const std::string& k, const std::string& v) {
        out[k] = v;
    });
    CHECK(n == 4);
    CHECK(out["simple"] == "Hello\nWorld\t\"quoted\"\\/");
    CHECK(out["cyr"] == "Привет");
    CHECK(out["emoji"] == "\xF0\x9F\x9A\x80");
    CHECK(out["empty"].empty());

    // Malformed JSON stops gracefully without UB
    RawPatchMap bad;
    CHECK(ParseJsonStringMap("not json", [&](const std::string& k, const std::string& v) { bad[k] = v; }) == 0);
    CHECK(ParseJsonStringMap("{\"a\": \"unterminated", [&](const std::string& k, const std::string& v) { bad[k] = v; }) == 0);
    CHECK(ParseJsonStringMap("{\"a\": \"\\uZZZZ\"}", [&](const std::string& k, const std::string& v) { bad[k] = v; }) == 0);
    CHECK(bad.empty());
}

static void TestEdlpParser() {
    LocArena arena;
    LocPatchMap map;
    size_t loaded = 0;

    auto bin = BuildEdlp({
        { "k1", "Alpha" },
        { "k2", "Флотоносец" },
        { "k3", "" }
    });
    CHECK(ParseEdlpBuffer(bin.data(), bin.size(), arena, map, &loaded));
    CHECK(loaded == 3 && map.size() == 3);
    CHECK(std::string_view(map["k2"]->utf8, map["k2"]->len) == "Флотоносец");
    CHECK(map["k3"]->len == 0 && map["k3"]->utf8[0] == '\0');

    // Layered override: second EDLP overrides k1 while preserving k2
    auto overlay = BuildEdlp({ { "k1", "Alpha-Patched" } });
    CHECK(ParseEdlpBuffer(overlay.data(), overlay.size(), arena, map, &loaded));
    CHECK(loaded == 1 && map.size() == 3);
    CHECK(std::string_view(map["k1"]->utf8, map["k1"]->len) == "Alpha-Patched");
    CHECK(std::string_view(map["k2"]->utf8, map["k2"]->len) == "Флотоносец");

    // Reject bad magic, wrong version, truncated header
    LocArena a2;
    LocPatchMap m2;
    auto badVer = BuildEdlp({ { "a", "b" } }, 2);
    CHECK(!ParseEdlpBuffer(badVer.data(), badVer.size(), a2, m2, &loaded));
    auto badMagic = bin;
    badMagic[0] = 'X';
    CHECK(!ParseEdlpBuffer(badMagic.data(), badMagic.size(), a2, m2, &loaded));
    CHECK(!ParseEdlpBuffer(bin.data(), 8, a2, m2, &loaded));

    // Truncated entry payload stops cleanly after valid entries
    auto trunc = BuildEdlp({ { "ok", "123" }, { "cut", "long_value" } });
    trunc.resize(trunc.size() - 4);
    CHECK(ParseEdlpBuffer(trunc.data(), trunc.size(), a2, m2, &loaded));
    CHECK(loaded == 1 && m2.size() == 1 && m2.count("ok") == 1 && m2.count("cut") == 0);
}

static void TestPolicyAndLayerResolution() {
    LocArena arena;
    LocPatchMap locPatches, enPack, ruPack;
    InsertLocPatch(arena, locPatches, "k_both", 6, "RU_PATCH", 8);
    InsertLocPatch(arena, ruPack,     "k_both", 6, "RU_PACK", 7);
    InsertLocPatch(arena, ruPack,     "k_ru_only", 9, "RU_BASE", 7);
    InsertLocPatch(arena, enPack,     "k_both", 6, "EN_PACK", 7);

    // 1. RU client, default RU UI -> applies locPatches only
    LocPolicy ruDef{ true, true, true, true, false, false };
    CHECK(IsLocActive(ruDef) && IsRawActive(ruDef));
    const PatchedText* r1 = ResolveLocOverride(ruDef, "k_both", locPatches, enPack, ruPack);
    CHECK(r1 && std::string_view(r1->utf8, r1->len) == "RU_PATCH");
    CHECK(ResolveLocOverride(ruDef, "k_ru_only", locPatches, enPack, ruPack) == nullptr);

    // 2. RU client, switched to EN UI -> uses enPack, disables RU patches
    LocPolicy ruToEn{ true, true, true, true, true, true };
    CHECK(!IsLocActive(ruToEn) && !IsRawActive(ruToEn));
    const PatchedText* r2 = ResolveLocOverride(ruToEn, "k_both", locPatches, enPack, ruPack);
    CHECK(r2 && std::string_view(r2->utf8, r2->len) == "EN_PACK");

    // 3. EN client, auto_ru_only=true, not explicitly switched -> RU patches disabled, ruPack still fallback if uiLangEn=false
    LocPolicy enAuto{ false, true, true, true, false, false };
    CHECK(!IsLocActive(enAuto) && !IsRawActive(enAuto));
    const PatchedText* r3 = ResolveLocOverride(enAuto, "k_both", locPatches, enPack, ruPack);
    CHECK(r3 && std::string_view(r3->utf8, r3->len) == "RU_PACK");

    // 4. EN client, explicitly switched to RU UI -> locPatches overlays ruPack!
    LocPolicy enToRu{ false, true, true, true, false, true };
    CHECK(IsLocActive(enToRu) && IsRawActive(enToRu));
    const PatchedText* r4 = ResolveLocOverride(enToRu, "k_both", locPatches, enPack, ruPack);
    CHECK(r4 && std::string_view(r4->utf8, r4->len) == "RU_PATCH");
    const PatchedText* r5 = ResolveLocOverride(enToRu, "k_ru_only", locPatches, enPack, ruPack);
    CHECK(r5 && std::string_view(r5->utf8, r5->len) == "RU_BASE");

    // 5. EN client, EN UI -> nullptr (native EN text)
    LocPolicy enNative{ false, true, true, true, true, true };
    CHECK(ResolveLocOverride(enNative, "k_both", locPatches, enPack, ruPack) == nullptr);
}

static void TestPluginIniParsing() {
    std::string id;
    bool en = false;
    CHECK(ParsePluginConfigLine("plugin_alpha=1\n", id, en) && id == "alpha" && en);
    CHECK(ParsePluginConfigLine("plugin_beta_mod=0\r\n", id, en) && id == "beta_mod" && !en);
    CHECK(!ParsePluginConfigLine("plugin_=1\n", id, en));
    CHECK(!ParsePluginConfigLine("enable_loc=1\n", id, en));
    CHECK(!ParsePluginConfigLine("plugin_no_eq\n", id, en));
}

static void TestRepoPatchFiles() {
    // Verify real shipped JSON & EDLP files in cyrillic-hook/ parse cleanly!
    std::vector<uint8_t> bytes;
    if (ReadFileBytes("ed_loc_patch.json", bytes)) {
        LocArena a;
        LocPatchMap m;
        std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const size_t n = ParseJsonStringMap(sv, [&](const std::string& k, const std::string& v) {
            std::string lk = k;
            for (char& ch : lk) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 0x20);
            InsertLocPatch(a, m, lk.data(), lk.size(), v.data(), v.size());
        });
        CHECK(n >= 50 && m.size() == n);
    }
    if (ReadFileBytes("ed_raw_patch.json", bytes)) {
        RawPatchMap raw;
        std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const size_t n = ParseJsonStringMap(sv, [&](const std::string& k, const std::string& v) {
            raw[k] = v;
        });
        CHECK(n >= 50 && raw.size() == n);
    }
    if (ReadFileBytes("ed_loc_en.bin", bytes)) {
        LocArena a;
        LocPatchMap m;
        size_t loaded = 0;
        CHECK(ParseEdlpBuffer(bytes.data(), bytes.size(), a, m, &loaded));
        CHECK(loaded > 100000 && m.size() == loaded);
    }
    if (ReadFileBytes("ed_loc_ru.bin", bytes)) {
        LocArena a;
        LocPatchMap m;
        size_t loaded = 0;
        CHECK(ParseEdlpBuffer(bytes.data(), bytes.size(), a, m, &loaded));
        CHECK(loaded > 100000 && m.size() == loaded);
    }
}

static void TestSimpleHtmlSpanExtraction() {
    size_t s = 0, l = 0;
    const std::string_view rigHtml =
        "<p align=\"center\"><font face=\"Telegrama Render\" size=\"14\" color=\"#ffffff\" "
        "letterSpacing=\"0.00\" kerning=\"1\">RIGS</font></p>";
    CHECK(edloc::ExtractSingleHtmlTextSpan(rigHtml, s, l));
    CHECK(rigHtml.substr(s, l) == "RIGS");

    const std::wstring_view chanceHtmlW =
        L"<p align=\"left\"><font size=\"26\" color=\"#ff0000\" "
        L"letterSpacing=\"0.00\" kerning=\"1\">Success ChANCE:</font></p>";
    CHECK(edloc::ExtractSingleHtmlTextSpanW(chanceHtmlW, s, l));
    CHECK(chanceHtmlW.substr(s, l) == L"Success ChANCE:");

    // Multi-segment HTML must be rejected so sentences are never partially altered
    CHECK(!edloc::ExtractSingleHtmlTextSpan("<font>A</font><font>B</font>", s, l));
    CHECK(!edloc::ExtractSingleHtmlTextSpan("<p>Hello <b>World</b></p>", s, l));
    // Plain text (no tags), empty tags, and unclosed tags must be rejected
    CHECK(!edloc::ExtractSingleHtmlTextSpan("RIGS", s, l));
    CHECK(!edloc::ExtractSingleHtmlTextSpan("<p>   </p>", s, l));
    CHECK(!edloc::ExtractSingleHtmlTextSpan("<p>RIGS</p", s, l));
}

int main() {
    TestArenaAndAlignment();
    TestJsonParser();
    TestEdlpParser();
    TestPolicyAndLayerResolution();
    TestPluginIniParsing();
    TestRepoPatchFiles();
    TestSimpleHtmlSpanExtraction();
    std::printf("test_loc_core: %d passed, %d failed\n", g_Pass, g_Fail);
    return g_Fail ? 1 : 0;
}
