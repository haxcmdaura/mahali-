# Build a release Mahali.exe and a CPack NSIS installer on Windows.
#
# Requirements:
#   - Qt 6 for Windows (MinGW or MSVC) with windeployqt.exe
#   - CMake 3.16+, Ninja (or another generator), NSIS (CPack downloads it if absent)
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File packaging\windows\build-installer.ps1
#   powershell -ExecutionPolicy Bypass -File packaging\windows\build-installer.ps1 `
#       -QtDir C:\Qt\6.7.2\mingw_64 -BuildDir build-release
param(
    [string]$QtDir = $env:QTDIR,
    [string]$BuildDir = "build-release",
    [string]$Generator = "Ninja"
)

$ErrorActionPreference = "Stop"

if (-not $QtDir) {
    throw "QtDir is not set. Pass -QtDir C:\Qt\6.7.2\mingw_64 or set QTDIR."
}

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$BuildPath = Join-Path $Root $BuildDir
$Windeployqt = Join-Path $QtDir "bin\windeployqt.exe"

if (-not (Test-Path $Windeployqt)) {
    throw "windeployqt.exe not found under $QtDir\bin."
}

$QtBin = Join-Path $QtDir "bin"
if ($env:PATH -notlike "*$QtBin*") {
    $env:PATH = "$QtBin;$env:PATH"
}

Write-Host "==> Configuring Mahali (Release)"
cmake -S $Root -B $BuildPath -G $Generator `
    -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_PREFIX_PATH=$QtDir `
    -DMAHALI_WINDEPLOYQT=$Windeployqt
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Host "==> Building Mahali"
cmake --build $BuildPath --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

Write-Host "==> Building NSIS installer (windeployqt runs from the install rule)"
Push-Location $BuildPath
try {
    cpack -G NSIS -C Release
    if ($LASTEXITCODE -ne 0) { throw "CPack NSIS failed." }
} finally {
    Pop-Location
}

Write-Host "==> Done. Look for Mahali-*.exe in $BuildPath."
