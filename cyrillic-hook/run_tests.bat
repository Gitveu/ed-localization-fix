@echo off
setlocal EnableDelayedExpansion

if not defined VSCMD_VER (
    set "VCVARS="
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if not defined VCVARS (
        echo ERROR: Could not locate vcvars64.bat via vswhere. Run from x64 Native Tools Command Prompt.
        exit /b 1
    )
    call "!VCVARS!" >nul
    if errorlevel 1 exit /b %errorlevel%
)

set "FAILED=0"

for %%T in (test_loc_core test_plugin_loader) do (
    echo === Building and running %%T ===
    cl /nologo /std:c++20 /utf-8 /O2 /EHsc /W4 %%T.cpp /Fe:%%T.exe
    if errorlevel 1 (
        set "FAILED=1"
    ) else (
        %%T.exe
        if errorlevel 1 set "FAILED=1"
    )
    del /Q %%T.obj %%T.exe 2>nul
)

echo === Validating JSON patches ===
python validate_patches.py
if errorlevel 1 set "FAILED=1"

if "!FAILED!"=="1" (
    echo.
    echo TESTS FAILED.
    exit /b 1
)
echo.
echo ALL TESTS PASSED.
exit /b 0
