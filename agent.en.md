[Русский](agent.md) | **English**

# Localization and Font Analysis for `Elite Dangerous` (`4.4.2.1`)

**Build:** `2026.10.23.334925` (`EliteDangerous64.exe`, version `4.4.2.1`)  
**Game directory (example):** `<Steam>\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64`  
**Repository:** `ed-localization-fix`

---

## 1. `Win64` virtual filesystem and path hashing

Inside `Win64`, assets are distributed across 16 subdirectories (`00`..`0f`) using 40-character lowercase hex filenames and an integrity index `Win64\data.ovx` (102,957 entries).

Virtual-to-physical path resolution (`0x1406F4D60` → `0x140543970`):
1. Checks the hashed-FS flag `byte [0x145F2C3D1]` (getter `0x1406E5D30`).
2. Replaces all `/` with `\` in the input path (for example `Win64/Global/Localised/Russian/RU.ovl`).
3. Splits on the first `\`:
   - prefix: `Win64`,
   - suffix **including the leading `\`**: `\Global\Localised\Russian\RU.ovl`.
4. Lowercases the suffix (`0x14054C6E0`): `\global\localised\russian\ru.ovl`.
5. Computes standard **SHA-1** (`0x140543970`) as 40 lowercase hex characters.
6. Disk path: `Win64\0<first_hex_char>\<40_hex_chars>`.

---

## 2. `FREA` container format and decryption

File loader (`0x1405710F3..0x140571A7B`):
1. Reads the first 6 bytes (`0x1405712BD..0x14057130A`):
   - `[0..4)`: signature `FREA` or `FREE`;
   - `[4..6)`: `uint16_le` key index into global table `0x145F2A160` (count at `0x145F2A158`).
2. Key table initialization (`0x1401E4F34..0x1401E4F77`):
   - 1 entry at `0x145E66030` (268-byte DER `RSAPublicKey`, **RSA-2048**, `e = 3`).
3. Reads `RSA_size = 256` bytes at offset `6` and decrypts with `RSA_public_decrypt(..., RSA_PKCS1_PADDING)` (`0x144910520`).
4. Removing PKCS#1 v1.5 padding yields a **244-byte block**:
   - `[0..4)`: `uint32_le` exact plaintext OVL size;
   - `[4..36)`: 32-byte **AES-256** key XORed byte-wise with the 40-char lowercase SHA-1 filename (`key[i] ^= sha1_hex[i % 40]`, `0x1405719DE..0x1405719F6`);
   - `[36..244)`: first **208 bytes** of the plaintext OVL (starts with `FRES\x08\x13\x00\x01`, Cobra OVL v19).
5. Remaining bytes (`[262..]`) are decrypted with **AES-256-ECB** without padding (`EVP_aes_256_ecb`, NID `426`, `0x14563B2C0`), appended to the first 208 bytes, and truncated to `[0..4)`.
6. Branch `0x140571A5D`: if a file does not start with `FREA`/`FREE`, it is treated as plaintext (`header_offset = 0`).

---

## 3. Localization archives (`\global\localised\...`)

All 6 language packs are Cobra OVL v19 (`FRES`) files with a single zlib-compressed `STATIC` archive containing 2 resource types:
- `Project:ScaleformLanguageData:scaleformlanguagedata` (1 file: `mainfonts`),
- `FGDK:Text:txt` (~179k UTF-8 localized strings: `uint32 len` + `utf8_bytes`).

| Language | Virtual path | File in `Win64` | OVL size (B) | `FGDK:Text:txt` entries | `mainfonts` → SWF lib |
| :--- | :--- | :--- | ---: | ---: | :--- |
| **English (UK)** | `\global\localised\english\uk.ovl` | `02\21903df0cbbbfc40290cac095519f073d5567c0b` | 14,563,334 | 179,164 | `fonts_roman` |
| **Russian (RU)** | `\global\localised\russian\ru.ovl` | `04\4039d1b36ee5e4b1a2e6827932e4b5ae3419d7dc` | 15,576,667 | 178,945 | `fonts_cyrillic` |
| **French (FR)** | `\global\localised\french\fr.ovl` | `09\9f9d3f57133902a3e0259ba92d0a594aae0f94da` | 15,010,241 | 178,945 | `fonts_roman` |
| **German (DE)** | `\global\localised\german\de.ovl` | `0e\e17afb98babb140c03d46525310b9a6029f6aaeb` | 14,960,231 | 178,945 | `fonts_roman` |
| **Spanish (ES)** | `\global\localised\spanish\es.ovl` | `01\1c3c0045b6355ff822a5497d45af51a6347c4871` | 14,809,859 | 178,945 | `fonts_roman` |
| **Portuguese (BR)** | `\global\localised\portuguese\br.ovl` | `0c\cf5470a3402e4e3c5ea75bfcc8be0768766922cc` | 14,813,664 | 178,945 | `fonts_roman` |

### Font mapping in `mainfonts.scaleformlanguagedata`
- **EN / FR / DE / ES / PT-BR (`fonts_roman`)**:
  - `$ParagraphFont`, `$BoldParagraphFont` → `Sintony`
  - `$TitleFont` → `Euro Caps`
  - `$NumeralFont` → `Telegrama Render`
- **RU (`fonts_cyrillic`)**:
  - `$ParagraphFont`, `$BoldParagraphFont`, `$TitleFont`, `$NumeralFont`, plus direct remaps of `Euro Caps`, `Sintony`, `Telegrama Render` → **`Hypatia Sans Pro`**

---

## 4. Font archives (`fonts_roman.gfx` and `fonts_cyrillic.gfx`)

Both font libraries reside inside **`\global\global.ovl`** (`Win64\09\95b6ccd26144a6d2d9d2b64d410b361f8d19dd58`, 22,101,354 B) as `FGDK:GFx4:gfx` resources in compressed Scaleform **CFX v27** format (`CFX` + `0x1B` + `uint32_le uncomp_size` + zlib SWF stream):
- **`fonts_roman.gfx`** (`hash=0x648cf40b`): 373,120 B (CFX) → 757,768 B (GFX / SWF)
- **`fonts_cyrillic.gfx`** (`hash=0x6504b249`): 161,487 B (CFX) → 323,592 B (GFX / SWF)

| Archive | `DefineFont3` | Total glyphs | Cyrillic | Coverage |
| :--- | :--- | ---: | ---: | :--- |
| `fonts_roman` | `Telegrama Render` (`id=1`) | 116 | **0** | Latin only |
| `fonts_roman` | `Euro Caps` (`id=2`) | 283 | **24** | Uppercase only `ЁБГДЖЗИЙКЛОПУФЦЧШЩЪЫЬЭЮЯ` (missing `АВЕКМНОРСТХ` and all lowercase) |
| `fonts_roman` | `Sintony Bold` (`id=3`) | 272 | **24** | Same partial uppercase set |
| `fonts_roman` | `Sintony` (`id=4`) | 272 | **24** | Same partial uppercase set |
| `fonts_roman` | `Arial` (`id=5`, `id=7`) | 2,137 | **207** | Full Cyrillic, but unbound to UI slots |
| `fonts_cyrillic` | `Hypatia Sans Pro` (`id=1`) | 1,060 | **135** | Full Cyrillic + Latin |

---

## 5. On-disk modification constraints

1. **`FREA` cannot be re-signed:** the 256-byte header is encrypted with Frontier's private RSA-2048 key; the client only holds the public key.
2. **`Win64\data.ovx` integrity checks:** each entry stores the 40-char SHA-1 path and 128-char **Keccak/SHA3-512** content hash (`0x140A92780..0x140A9290C`), verified at startup and in the background by `HackerChaff` / `HCOI` (`0x1428BAE60`).
3. Modifying `global.ovl` or `uk.ovl` on disk breaks file validation; therefore all fixes are applied strictly in memory at runtime.

---

## 6. Repository layout

- `extracted/` — extracted localization dictionaries (`english_uk.json`, `russian_ru.json`).
- `cyrillic-hook/` — C++20 proxy DLL (`DINPUT8.dll`, `dinput8.cpp`, `dinput8.def`), `version.h`/`version.rc`, `build.bat`, `pack_release.ps1`, `validate_patches.py`, `pack_loc_bin.py`, `ed_loc_patch.json`, `ed_raw_patch.json`, `ed_custom_fonts.gfx`, `ed_loc_en.bin`, `ed_loc_ru.bin`.
- Local-only (gitignored): `ovl/`, `fonts/`, `tools/`, `dist/`.

---

## 7. `MainFonts` and Scaleform `FontLib` / `FontMap`

```c
struct FontMapEntry {            // 0x18 bytes
    const char* alias;           // +0x00 ("$ParagraphFont", "$TitleFont", ...)
    const char* target;          // +0x08 ("Sintony", "Euro Caps", "Hypatia Sans Pro")
    uint16_t    flags;           // +0x10 (GFx::FontMap::MapFontFlags: 0x0 = Normal, 0x2 = Bold)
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
```

Scaleform GFx4 `FontMap::MapFont` (`0x14030BF40`) is strictly 1-to-1 with no glyph fallback chain, and `GFx::FontProvider` is not installed. Consequently, `Arial` inside `fonts_roman.gfx` is never used as a fallback.

---

## 8. Standalone C++20 proxy DLL (`DINPUT8.dll`)

- Built with MSVC x64 (`/std:c++20 /O2 /MT /LD /EHsc /W4`), static CRT, forwards `@1..@6` lazily to `System32\dinput8.dll` (switched from `XINPUT9_1_0.dll` in `v1.1.0` to avoid colliding with EDBF / EDUP).
- All 13 hooks/tables are discovered via AOB patterns or PE IAT/rdata scans (no hardcoded RVAs):
  1. `RegisterScaleformLanguageData` (`0x14453E910`, one-shot with prologue restore)
  2. `GFx::FontManager::CreateFontHandle` (`0x1402ABCF0`)
  3. `GFx::LoadProcess::AddFontDataResource` (`0x140246E80`)
  4. `OverlayResourceDomain::Find` (`0x1406F43A0`) — `:txt` overrides, `fonts_cyrillic:gfx` in-place swap, and `DefaultExtendedCharacterSet:kerning`
  5–6. `TextField::textSet` / `htmlTextSet` (`0x1404A5B20` / `0x1404A6A00`)
  7–9. 3D `TextMesh` tables (`0x145f9d2e0` / `0x145f9d3e0`), `d3d11.dll!D3D11CreateDevice` IAT → `ID3D11Device::CreateTexture2D` vtbl[5], and `TextMeshEncode` (`0x142881240`)
  10–12. High-FOV UI hooks: `ComputeUiFovOffsetMatrix` (`0x1445e74d0`), `UiPanelInitSurface` (`0x1444e8510`), `UiPanelPostInit` (`0x1445343c0`)
  13. `LookupEngineerField` (`0x140E799A0`)

---

## 9. Zero-allocation localization patch engine (`LocArena` + `EDLP` v1)

- All `:txt` lookups pass through `OverlayResourceDomain::Find` (`0x1406F43A0`), returning `ResourceEntry*` whose `data_ptr` (`+0x8`, low 2 tag bits `== 0`) points to `{ uint32_t len; char utf8[]; }`.
- `LocArena` allocates 8-byte aligned entries in 1 MB+ chunks (`data_ptr & 3 == 0`).
- `g_LocPatches`, `g_EnPatches`, and `g_RuPatches` use C++20 transparent `std::string_view` lookup for 0 heap allocations on the hot path.
- `EDLP` v1 binary packs load ~179k strings in ~20–40 ms.

---

## 10. Fixing UI squares and the `Ь → Й` bug in `Euro Caps`

- In stock `fonts_roman.gfx`, `Euro Caps` has identical 34-byte contours for `Й` (`U+0419`) and `Ь` (`U+042C`), and `ru.ovl` omits `Sintony Bold` from `FontMap` while individual `.gfx` modules embed broken local `DefineFont3` tags.
- `Hook_CreateFontHandle` and `Hook_AddFontDataResource` redirect all non-icon/non-symbol text fonts either to `Hypatia Sans Pro` (default) or to the 4 patched fonts from `ed_custom_fonts.gfx` when enabled.

---

## 11. Raw / server string overrides (`ed_raw_patch.json`)

- `TextField::textSet` and `htmlTextSet` are located via the AS3 `TextField` property table in `.rdata` (`0x144E193C0`).
- Exact UTF-8 matches substitute a temporary stack `AS3Value` / `ASStringNode` (`RefCount = 0x40000000`).

---

## 12. 3D `TextMesh` renderer (Odyssey terminals: `Ь`, `Ъ`, and kerning)

- Concourse terminal screens use Cobra's 3D `TextMesh` renderer with two `1024×2048` `DXGI_FORMAT_BC4_UNORM` atlases (8×16 grid of `128×128` right-aligned cells).
- Stock atlases omit `Ь` and `Ъ` (cells `85` and `86` are empty); `utf8ToByte` (`0x145f9d3e0`) falls back to `Й`.
- At runtime:
  1. `PatchTextMeshTablesOnce` extends `utf8ToByte` (`74 → 78`) and maps `0xCB → 85` (`Ь`) and `0xCC → 86` (`Ъ`).
  2. `Hook_CreateTexture2D` injects `Ь` by copying BC4 blocks from cell `81` (`Ы`) shifted right by +5 blocks (preserving scratches on the worn atlas) and synthesizes `Ъ` from `Ь` + top bar across mip levels `0..5`.
  3. `DefaultExtendedCharacterSet:kerning` is patched (`248 → 251`) to add `П` (`-0.17`), `Ь` (`-0.24`), `Ъ` (`-0.17`) and tighten narrow Cyrillic letters (`Б`, `З`, `К`, `Ч`, `Э`, `Я`).

---

## 13. Active text patches (`ed_loc_patch.json` and `ed_raw_patch.json`)

- `ed_loc_patch.json` (80 keys): Frontier Issue #84640 fixes, missing Odyssey suit feedback subtitles (`v01_suitfeedback_*`), `commonui_*`, unified `Флотоносец`, `Lynx Highliner`, duplicate `location_system_name`, `$TitleFont` distance units, and clipped `Mk II` module titles.
- `ed_raw_patch.json` (87 strings): server strings (`Mysterious Stranger`, `Stronghold Carrier`) and hardcoded 3D carrier jump / settlement room signage.

---

## 14. Interactive overlay (`F6`) and high-FOV UI fix (`0x1445e74d0`)

- Layered `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED` window shown only when `EliteDangerous64.exe` is focused; captures keyboard input exclusively while open.
- `ComputeUiFovOffsetMatrix` (`0x1445e74d0`) shifts UI panels toward the camera by $d = 1.10$, pushing curved panel edges (`Outfitting`, `Notifications`, `HUD`) past screen bounds at high FOV.
- Flat panels (`MainMenu`, `MainMenuIntro`, `FrontEnd`, `MapUI`) are tagged in the low 4 mantissa bits of `dist` (`[panelObj + 0x730]`, tag `0xA`) for 0% shift; curved panels receive edge compensation (`ui_fov_curve=0.150`, adjustable live in the overlay).

---

## 15. Custom EN-style Cyrillic font pack (`ed_custom_fonts.gfx`)

- Built by `cyrillic-hook/build_custom_font_gfx.py` (uses `fontTools` with `Jura-VF.ttf`, `Play-Regular.ttf`, `Play-Bold.ttf`).
- Keeps 100% original Latin/numeral glyphs from `fonts_roman.gfx` and appends 73 Cyrillic glyphs directly into SWF `DefineFont3` tags (`Telegrama Render`, `Euro Caps`, `Sintony Bold`, `Sintony`, plus `Hypatia Sans Pro` fallback).
- Swapped via **in-place `memcpy`** into Cobra's native `fonts_cyrillic:gfx` buffer (161,487 B → ~126 KB, updating only `size@+0x8`) because `GFxMemoryFile::~GFxMemoryFile` (`0x14076097A`) calls `Cobra::Free(ptr@+0x0)`.
- Disabled by default (`custom_fonts=0`); overlay indicates `(restart*)` when toggled and `(no file)` if `ed_custom_fonts.gfx` is absent.
- Full Scaleform font bypass: `Disable square fix (restart)` (`disable_font_fix=0|1` in `ed_loc_config.ini`) skips font replacement in `RegisterScaleformLanguageData`, `CreateFontHandle`, `AddFontDataResource`, and `LoadCustomFontGfx`, keeping stock client fonts while preserving client language detection.

---

## 16. Symmetric live `RU ↔ EN` UI switching (`ed_loc_en.bin` / `ed_loc_ru.bin`)

- Both `EDLP` v1 packs (`ed_loc_en.bin` ~19 MB, `ed_loc_ru.bin` ~26.8 MB) are loaded lazily via `LoadEdlpPackLocked()` (`EnsureEnPackLoaded()` / `EnsureRuPackLoaded()`).
- Defaults to matching the detected client language unless `ui_lang_en` is set explicitly in `ed_loc_config.ini`.
- Switching an EN client to RU overlays `ed_loc_patch.json` and `ed_raw_patch.json` on top of `ed_loc_ru.bin`. Missing `.bin` files are flagged `(no .bin)` in the overlay.

---

## 17. Versioning, diagnostics, maintenance, and other fixes

- **Unified version (`cyrillic-hook/version.h` + `version.rc`):** embedded in PE `VS_VERSION_INFO`, overlay title (`ED RU FIX v1.0.0`), `ed_cyrillic_font.log` header (with git hash and `EliteDangerous64.exe` version from `RT_VERSION`), `config_version=1`, and release zip name (`ed-ru-fix-v<ver>-ed<game>.zip`).
- **Diagnostics and logging:** startup rotation (`ed_cyrillic_font.log` → `ed_cyrillic_font.prev.log`), `SRWLOCK` thread-safety, 512 KB session cap (bypassed by `[CRASH]`), co-located proxy DLL detection (`[init] Co-located proxy DLLs: ...`), always-visible hook counter (`13/13` or red warning `⚠ Hooks: X/13`), and optional `debug_dump=1` (`ed_raw_dump.log`).
- **Overlay and DLL lifecycle:** `Auto / RU / EN` overlay language (`overlay_lang=0|1|2`), human-readable hotkey names (`MapVirtualKeyW` + `GetKeyNameTextW`), monitor work-area clamping (`ClampOverlayToMonitor`), and safe `DLL_PROCESS_DETACH` (`lpvReserved != nullptr` guard).
- **Validation and CI (`validate_patches.py`, `.github/workflows/`):** `validate_patches.py` checks JSON integrity, UTF-8 without BOM, duplicates, and buffer size limits; `build-hook.yml` builds on `cyrillic-hook/**` changes and `release.yml` publishes release zips on `v*` tags.
- **Engineer Homeworld fix (`Hook_LookupEngineerField`):** normalizes server-translated Russian system names (`Алиот`, `Сириус`, `Ахенар`, `Солнце`/`Сол`, `Колония`, `Вега`, `Процион`, `Альтаир`) and logs any unmapped non-ASCII `Homeworld`.
- **Crash logger (`CrashVehHandler`):** `AddVectoredExceptionHandler` logs fatal exceptions with `module+RVA`, registers, and 16 stack frames.
