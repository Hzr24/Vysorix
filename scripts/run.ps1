# Vysorix Run Script
$ErrorActionPreference = "Stop"

$UcrtBin = "C:\Ruby40-x64\msys64\ucrt64\bin"
if (Test-Path $UcrtBin) {
    $env:PATH = "$UcrtBin;$env:PATH"
}

$env:QT_PLUGIN_PATH = "C:\Ruby40-x64\msys64\ucrt64\share\qt6\plugins"

$ExePath = Join-Path $PSScriptRoot "..\build\Vysorix.exe"
if (!(Test-Path $ExePath)) {
    Write-Host "Vysorix.exe not found. Building first..." -ForegroundColor Yellow
    & "$PSScriptRoot\build.ps1"
}

Write-Host "==> Launching Vysorix..." -ForegroundColor Cyan
& $ExePath
