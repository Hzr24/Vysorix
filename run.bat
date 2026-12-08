@echo off
setlocal
set PATH=C:\Ruby40-x64\msys64\ucrt64\bin;%PATH%
set QT_PLUGIN_PATH=C:\Ruby40-x64\msys64\ucrt64\share\qt6\plugins

if not exist build\Vysorix.exe (
    echo Vysorix.exe not found. Building first...
    call build.bat
)

echo ==^> Launching Vysorix...
start "" build\Vysorix.exe
endlocal
