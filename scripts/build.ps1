# Vysorix Build Script
param(
    [string]$BuildType = "Release",
    [switch]$RunTests = $true
)

$ErrorActionPreference = "Stop"

# Set PATH to include MSYS2 UCRT64 toolchain
$UcrtBin = "C:\Ruby40-x64\msys64\ucrt64\bin"
if (Test-Path $UcrtBin) {
    $env:PATH = "$UcrtBin;$env:PATH"
}

$BuildDir = Join-Path $PSScriptRoot "..\build"

Write-Host "==> Configuring CMake ($BuildType)..." -ForegroundColor Cyan
cmake -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=$BuildType

Write-Host "==> Compiling Vysorix..." -ForegroundColor Cyan
cmake --build $BuildDir

if ($RunTests) {
    Write-Host "==> Running Automated Tests..." -ForegroundColor Cyan
    ctest --test-dir $BuildDir --output-on-failure
}

Write-Host "==> Build complete!" -ForegroundColor Green
