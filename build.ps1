#Requires -Version 5.1
param(
    [switch]$DebugBuild
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $ProjectRoot "build"
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Please install Visual Studio 2022 with C++ Desktop Development workload."
}
$vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInstall) {
    $vsInstall = & $vswhere -latest -products * -property installationPath
}
$vcvars = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

$sources = @(
    "src\main.cpp",
    "src\config.cpp",
    "src\cursor_guard.cpp",
    "src\motion_engine.cpp",
    "src\d3d_renderer.cpp",
    "src\settings_ui.cpp",
    "src\tray_ui.cpp",
    "src\uiaccess_installer.cpp"
)

$outExe = Join-Path $BuildDir "FluidCursor.exe"
$optFlags = if ($DebugBuild) { "/Od /Zi /D_DEBUG /MDd" } else { "/O2 /GL /DNDEBUG /MT" }
$linkFlags = if ($DebugBuild) { "/DEBUG /SUBSYSTEM:WINDOWS" } else { "/LTCG /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS" }

$libs = @(
    "user32.lib",
    "gdi32.lib",
    "shell32.lib",
    "ole32.lib",
    "advapi32.lib",
    "dwmapi.lib",
    "d3d11.lib",
    "dxgi.lib",
    "dcomp.lib",
    "d3dcompiler.lib",
    "winmm.lib",
    "windowscodecs.lib",
    "shcore.lib",
    "comctl32.lib",
    "comdlg32.lib",
    "magnification.lib",
    "winhttp.lib",
    "gdiplus.lib"
) -join " "

$clCmd = "cl.exe /nologo /std:c++20 /EHsc /W4 /WX- /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN $optFlags /Fo`"build\\`" /Fe`"build\FluidCursor.exe`" $($sources -join ' ') /link $linkFlags $libs"

$batFile = Join-Path $BuildDir "run_build.bat"
@"
@echo off
call "$vcvars" >nul 2>&1
if errorlevel 1 exit /b 1
$clCmd
"@ | Set-Content -Path $batFile -Encoding ASCII

Write-Host "Building FluidCursor (C++20 / D3D11 / DirectComposition)..." -ForegroundColor Cyan
Push-Location $ProjectRoot
try {
    & cmd.exe /c "build\run_build.bat"
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}

$srcCfg = Join-Path $ProjectRoot "config.json"
$dstCfg = Join-Path $BuildDir "config.json"
if ((Test-Path $srcCfg) -and (-not (Test-Path $dstCfg))) {
    Copy-Item $srcCfg $dstCfg
}

Write-Host "Build succeeded: $outExe" -ForegroundColor Green
Get-Item $outExe | Select-Object Name, Length, LastWriteTime


# Temporary fork-only validation. Not part of the upstream fix.
if ($env:GITHUB_ACTIONS -eq "true") {
    $PSNativeCommandUseErrorActionPreference = $false
    Push-Location $ProjectRoot
    try {
        $baseRev = "3bacea3bc9a53b42180ebad805e7fb15a843b83b"
        & git fetch --no-tags --depth=1 origin $baseRev
        if ($LASTEXITCODE -ne 0) { throw "Cannot fetch original baseline" }
        & git show "$($baseRev):src/cursor_guard.cpp" | Set-Content -Path build\cursor_guard_baseline.cpp -Encoding utf8
        if ($LASTEXITCODE -ne 0) { throw "Cannot extract original baseline" }

        $testBat = Join-Path $BuildDir "run_validation_build.bat"
        @"
@echo off
call "$vcvars" >nul 2>&1
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++20 /EHsc /utf-8 /W4 /WX- tests\cursor_visibility.cpp /Fo"build\\" /Fe"build\cursor_visibility.exe"
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++20 /EHsc /utf-8 /W4 /WX- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Isrc tests\cursor_guard_native_validation.cpp build\cursor_guard_baseline.cpp /Fo"build\\" /Fe"build\cursor_guard_baseline.exe" /link $libs
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++20 /EHsc /utf-8 /W4 /WX- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Isrc tests\cursor_guard_native_validation.cpp src\cursor_guard.cpp /Fo"build\\" /Fe"build\cursor_guard_candidate.exe" /link $libs
if errorlevel 1 exit /b 1
"@ | Set-Content -Path $testBat -Encoding ASCII
        & cmd.exe /c "build\run_validation_build.bat"
        if ($LASTEXITCODE -ne 0) { throw "Validation test compilation failed" }
        & .\build\cursor_visibility.exe
        if ($LASTEXITCODE -ne 0) { throw "Visibility policy regression failed" }
        & .\build\cursor_guard_baseline.exe --baseline
        if ($LASTEXITCODE -eq 77) {
            Write-Host "Baseline native probe skipped: interactive desktop/cursor prerequisites unavailable." -ForegroundColor Yellow
        } elseif ($LASTEXITCODE -ne 0) {
            throw "Baseline native probe failed, exit $LASTEXITCODE"
        }
        & .\build\cursor_guard_candidate.exe --candidate
        if ($LASTEXITCODE -eq 77) {
            Write-Host "Candidate native probe skipped: interactive desktop/cursor prerequisites unavailable." -ForegroundColor Yellow
        } elseif ($LASTEXITCODE -ne 0) {
            throw "Candidate native probe failed, exit $LASTEXITCODE"
        }
        # An accepted probe skip must not leak exit code 77 to the Actions shell.
        $global:LASTEXITCODE = 0
    } finally {
        Pop-Location
    }
}
