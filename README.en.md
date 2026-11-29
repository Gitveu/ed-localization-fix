[Русский](README.md) | **English**

# ED RU FIX

Runtime localization, font, and UI fix for **Elite Dangerous** (`4.4.2.1`) via a proxy `XINPUT9_1_0.dll`. Original game files and `Win64` archives on disk are never modified.

<table>
  <tr>
    <th width="50%">Before (missing-glyph squares)</th>
    <th width="50%">After</th>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/chat-before.jpg"><img src="docs/images/chat-before.jpg" alt="Chat before fix" width="400"></a><br>
      <sub><a href="docs/images/chat-before.jpg">Full size</a></sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/chat-after.jpg"><img src="docs/images/chat-after.jpg" alt="Chat after fix" width="400"></a><br>
      <sub><a href="docs/images/chat-after.jpg">Full size</a></sub>
    </td>
  </tr>
</table>

## Features

- **Fonts and Cyrillic rendering:** fixes missing-glyph squares across UI screens, the `Ь → Й` glyph bug in `Euro Caps`, and missing `Ь` / `Ъ` glyphs plus kerning on Odyssey 3D terminals (`TextMesh`).
- **Optional EN-style font pack (`ed_custom_fonts.gfx`):** preserves the original English fonts (`Euro Caps`, `Telegrama Render`, `Sintony`) with added Cyrillic glyphs (off by default, toggleable in the overlay).
- **Text fixes:** 80 localization key overrides (`ed_loc_patch.json`, including Frontier Issue #84640) and 87 hardcoded 3D signs and server strings (`ed_raw_patch.json`).
- **Live `RU ↔ EN` UI switching:** works in both directions via `ed_loc_en.bin` and `ed_loc_ru.bin` (takes effect after relogging to the Main Menu, no launcher restart required).
- **High-FOV UI clipping fix:** compensates curved panel edge depth without altering world FOV.
- **Engineer Bill Turner (Alioth) fix:** restores distance calculation and Galaxy Map links in Russian localization.
- **Built-in overlay (`F6`):** live toggles for all options, auto-detect and switcher for overlay language (`Auto / RU / EN`).

### Font comparison

<table>
  <tr>
    <th width="50%">Default (<code>Hypatia Sans Pro</code>)</th>
    <th width="50%">EN-style (<code>ed_custom_fonts.gfx</code>)</th>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/font-hypatia.jpg"><img src="docs/images/font-hypatia.jpg" alt="Hypatia Sans Pro font" width="440"></a><br>
      <sub><a href="docs/images/font-hypatia.jpg">Full size</a></sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/font-en-style.jpg"><img src="docs/images/font-en-style.jpg" alt="EN-style custom font" width="440"></a><br>
      <sub><a href="docs/images/font-en-style.jpg">Full size</a></sub>
    </td>
  </tr>
</table>

## Files

Place the files inside `Products\elite-dangerous-odyssey-64\` next to `EliteDangerous64.exe`.

| File | Status | Purpose |
| :--- | :--- | :--- |
| `XINPUT9_1_0.dll` | Required | Proxy DLL containing all hooks and the overlay |
| `ed_loc_patch.json` | Required | Targeted localization key overrides (`:txt`) |
| `ed_raw_patch.json` | Required | Overrides for hardcoded 3D signs and server strings |
| `ed_custom_fonts.gfx` | Optional | EN-style font pack with full Cyrillic glyphs |
| `ed_loc_en.bin` | Optional | English UI pack for live `RU → EN` switching on an RU client |
| `ed_loc_ru.bin` | Optional | Russian UI pack for live `EN → RU` switching on an EN client |

Compatible with a local `d3d11.dll` (EDHM UI, etc.): `XINPUT9_1_0.dll` does not statically link `d3d11.dll` and hooks `D3D11CreateDevice` via the game's IAT.

## Installation and removal

1. Copy the files from a release archive (or `cyrillic-hook/`) into the game folder:
   ```text
   <Steam>\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64\
   ```
2. Run the game in **Borderless** or **Windowed** mode so the `F6` overlay can appear on top.
3. To uninstall completely, remove `XINPUT9_1_0.dll`, `ed_loc_*.json`, `ed_loc_*.bin`, `ed_raw_patch.json`, `ed_custom_fonts.gfx`, `ed_loc_config.ini`, and `ed_cyrillic_font*.log`.

## Overlay and configuration (`ed_loc_config.ini`)

- **Toggle:** `F6` (exclusively captures keyboard focus while open so keys do not leak into the game).
- **Navigation:** `↑` / `↓` select item, `←` / `→` / `Enter` / `Space` toggle/adjust, `Esc` or clicking outside closes the window. Drag by the title bar to reposition.
- **Custom hotkey:** close the game, open `ed_loc_config.ini` next to `XINPUT9_1_0.dll`, and set `hotkey_vk=` to the desired Windows virtual-key code (for example `117` = `F6`, `118` = `F7`, `45` = `Insert`, `36` = `Home`).
- **Overlay language:** switch directly in the menu (`Auto / RU / EN`) or set `overlay_lang=0|1|2` (`auto|ru|en`) in `ed_loc_config.ini`.
- **Disable font/square fix:** `Disable square fix (restart)` (`disable_font_fix=1` in `ed_loc_config.ini`) bypasses Scaleform font replacement after a game restart, leaving the client's stock fonts untouched.

## Diagnostics and game updates

- On every launch the previous log is rotated to `ed_cyrillic_font.prev.log` and the current session writes to `ed_cyrillic_font.log` (512 KB cap per session; `[CRASH]` dumps always bypass the cap).
- The `ed_cyrillic_font.log` header records the mod version, git commit hash, `EliteDangerous64.exe` version, and co-located proxy DLLs (`[init] Co-located proxy DLLs: d3d11.dll`, etc.) to diagnose conflicts with EDHM UI / ReShade.
- The overlay always displays the hook counter (`Hooks: 13/13`). If a game patch breaks any AOB pattern, a red warning `⚠ Hooks: X/13 (update mod!)` appears in the status bar.
- To capture untranslated raw/3D strings, set `debug_dump=1` in `ed_loc_config.ini`: unique unpatched ASCII strings from `TextField` and `TextMesh` will be written to `ed_raw_dump.log`.
- Before committing JSON patch edits, run `python cyrillic-hook\validate_patches.py` to check syntax, duplicates, and buffer size limits.

## Building from source

Requires Visual Studio (MSVC x64) and Python 3 (for `.bin` packing and JSON validation):

```cmd
cd cyrillic-hook
build.bat
```

To package a clean release archive or deploy all runtime files to the game folder:

```powershell
powershell -ExecutionPolicy Bypass -File cyrillic-hook\pack_release.ps1 -Deploy -Zip
```

Detailed reverse-engineering notes on file formats, addresses, and hooks are in [agent.en.md](agent.en.md).
