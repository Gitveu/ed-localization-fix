param(
    [switch]$Deploy,
    [switch]$Zip,
    [string]$GameDir = "D:\Progs\Steam\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64",
    [string]$OutZip  = ""
)

$ErrorActionPreference = "Stop"
$hookDir = $PSScriptRoot
$repoDir = Split-Path -Parent $hookDir

if (-not $Deploy -and -not $Zip) {
    $Deploy = $true
    $Zip = $true
}

$requiredFiles = @(
    "XINPUT9_1_0.dll",
    "ed_loc_patch.json",
    "ed_raw_patch.json"
)
$optionalFiles = @(
    "ed_custom_fonts.gfx",
    "ed_loc_en.bin",
    "ed_loc_ru.bin"
)

$filesToShip = @()
foreach ($f in $requiredFiles) {
    $p = Join-Path $hookDir $f
    if (-not (Test-Path $p)) {
        throw "Required runtime file missing: $p"
    }
    $filesToShip += $p
}
foreach ($f in $optionalFiles) {
    $p = Join-Path $hookDir $f
    if (Test-Path $p) {
        $filesToShip += $p
    } else {
        Write-Warning "Optional file not found (skipped): $f"
    }
}

if ($Deploy) {
    if (-not (Test-Path $GameDir)) {
        throw "Game directory not found: $GameDir"
    }
    foreach ($p in $filesToShip) {
        $name = Split-Path -Leaf $p
        Copy-Item -Path $p -Destination (Join-Path $GameDir $name) -Force
        Write-Host "[deploy] $name -> $GameDir"
    }
}

if ($Zip) {
    if ([string]::IsNullOrWhiteSpace($OutZip)) {
        $verStr = "0.0.0"
        $gameVer = "unknown"
        $verHeader = Join-Path $hookDir "version.h"
        if (Test-Path $verHeader) {
            $vh = Get-Content -Raw $verHeader
            if ($vh -match 'ED_FIX_VER_STR\s+"([^"]+)"')  { $verStr  = $Matches[1] }
            if ($vh -match 'ED_FIX_GAME_VER\s+"([^"]+)"') { $gameVer = $Matches[1] }
        }
        $distDir = Join-Path $repoDir "dist"
        New-Item -ItemType Directory -Force -Path $distDir | Out-Null
        $OutZip = Join-Path $distDir "ed-ru-fix-v$verStr-ed$gameVer.zip"
    }
    if (Test-Path $OutZip) {
        Remove-Item -Force $OutZip
    }
    Compress-Archive -Path $filesToShip -DestinationPath $OutZip -CompressionLevel Optimal
    $zipSize = (Get-Item $OutZip).Length
    Write-Host "[zip] Created $OutZip ($zipSize bytes, $($filesToShip.Count) files)"
}
