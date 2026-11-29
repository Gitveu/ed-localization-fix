@echo off
setlocal EnableDelayedExpansion

:: 1. Initialize MSVC x64 environment (skip if already initialized, e.g. in CI)
if not defined VSCMD_VER (
    set "VCVARS="
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if not defined VCVARS (
        if exist "D:\Progs\Visual Studio\VC\Auxiliary\Build\vcvars64.bat" (
            set "VCVARS=D:\Progs\Visual Studio\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if not defined VCVARS (
        echo ERROR: Could not locate vcvars64.bat via vswhere or fallback path.
        exit /b 1
    )
    call "!VCVARS!"
    if errorlevel 1 exit /b %errorlevel%
)

:: 2. Capture short git commit hash
set "GIT_HASH=nogit"
for /f "delims=" %%i in ('git rev-parse --short HEAD 2^>nul') do set "GIT_HASH=%%i"

:: 3. Compile version resource and proxy DLL
rc /nologo /fo version.res version.rc
if errorlevel 1 exit /b %errorlevel%

cl /nologo /std:c++20 /utf-8 /O2 /MT /LD /EHsc /W4 /DED_FIX_GIT_HASH=\"%GIT_HASH%\" xinput9_1_0.cpp version.res user32.lib gdi32.lib /link /DEF:xinput9_1_0.def /OUT:XINPUT9_1_0.dll
if errorlevel 1 exit /b %errorlevel%

del /Q xinput9_1_0.obj xinput9_1_0.lib xinput9_1_0.exp version.res 2>nul

:: 4. Auto-deploy to Elite Dangerous directory (ED_GAME_DIR -> Steam registry -> fallback)
set "GAME_DIR=%ED_GAME_DIR%"
if not defined GAME_DIR (
    for /f "tokens=2,*" %%a in ('reg query "HKCU\Software\Valve\Steam" /v SteamPath 2^>nul') do (
        set "STEAM_DIR=%%b"
        set "STEAM_DIR=!STEAM_DIR:/=\!"
        if exist "!STEAM_DIR!\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64\EliteDangerous64.exe" (
            set "GAME_DIR=!STEAM_DIR!\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64"
        )
    )
)
if not defined GAME_DIR (
    set "GAME_DIR=D:\Progs\Steam\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64"
)

if exist "%GAME_DIR%" (
    copy /Y XINPUT9_1_0.dll "%GAME_DIR%\XINPUT9_1_0.dll" >nul
    if errorlevel 1 (
        echo WARNING: Failed to copy XINPUT9_1_0.dll - close EliteDangerous64.exe first!
    ) else (
        echo Copied XINPUT9_1_0.dll to "%GAME_DIR%"
    )
)
