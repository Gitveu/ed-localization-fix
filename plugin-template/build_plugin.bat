@echo off
setlocal EnableDelayedExpansion

:: Usage:
::   build_plugin.bat                      -> builds ed_plugin_example.cpp -> ed_plugin_example.dll
::   build_plugin.bat my_plugin.cpp        -> builds my_plugin.cpp         -> my_plugin.dll
::   build_plugin.bat my_plugin.cpp out.dll

set "SRC=%~1"
if "%SRC%"=="" set "SRC=ed_plugin_example.cpp"
if not exist "%SRC%" (
    echo ERROR: Source file not found: %SRC%
    exit /b 1
)

for %%F in ("%SRC%") do set "BASE=%%~nF"
set "OUT=%~2"
if "%OUT%"=="" set "OUT=%BASE%.dll"

:: Locate SDK headers (cyrillic-hook\ed_plugin_sdk.h)
set "SDK_DIR=%~dp0..\cyrillic-hook"
if not exist "%SDK_DIR%\ed_plugin_sdk.h" (
    echo ERROR: ed_plugin_sdk.h not found in "%SDK_DIR%"
    exit /b 1
)

:: Initialize MSVC x64 toolchain
if not defined VSCMD_VER (
    set "VCVARS="
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if not defined VCVARS (
        echo ERROR: Visual Studio x64 toolchain ^(vcvars64.bat^) not found. Run from x64 Native Tools Command Prompt.
        exit /b 1
    )
    call "!VCVARS!" >nul
    if errorlevel 1 exit /b %errorlevel%
)

echo Building %OUT% from %SRC%...
cl /nologo /std:c++20 /utf-8 /O2 /MT /LD /EHsc /W4 /I"%SDK_DIR%" "%SRC%" user32.lib gdi32.lib /link /OUT:"%OUT%"
if errorlevel 1 exit /b %errorlevel%

del /Q "%BASE%.obj" "%BASE%.lib" "%BASE%.exp" 2>nul
echo OK: %OUT%
echo Copy %OUT% to ^<Elite Dangerous^>\Products\elite-dangerous-odyssey-64\plugins\%BASE%\
exit /b 0
