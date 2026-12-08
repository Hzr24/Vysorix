@echo off
setlocal EnableDelayedExpansion

:: ============================================================
:: Vysorix Standalone Packaging Script
:: Builds Release, then bundles a self-contained Vysorix.exe
:: distribution in dist\Vysorix\ that double-clicks on any
:: Windows 10/11 PC without needing MSYS2, Qt6, or PATH setup.
:: ============================================================

set UCRT_BIN=C:\Ruby40-x64\msys64\ucrt64\bin
set PATH=%UCRT_BIN%;%PATH%

set BUILD_DIR=%~dp0build
set DIST_DIR=%~dp0dist\Vysorix

:: ── 1. Build (Release) ─────────────────────────────────────
echo ==^> [1/5] Configuring CMake (Release)...
cmake -B "%BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release
if %ERRORLEVEL% neq 0 (
    echo [ERROR] CMake configuration failed.
    exit /b %ERRORLEVEL%
)

echo ==^> [2/5] Compiling Vysorix...
cmake --build "%BUILD_DIR%" --config Release
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Build failed.
    exit /b %ERRORLEVEL%
)

:: ── 2. Prepare clean dist directory ────────────────────────
echo ==^> [3/5] Preparing distribution directory...
if exist "%DIST_DIR%" (
    echo     Cleaning previous dist...
    rmdir /s /q "%DIST_DIR%"
)
mkdir "%DIST_DIR%"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Could not create dist directory.
    exit /b %ERRORLEVEL%
)

:: Copy the built executable
copy /Y "%BUILD_DIR%\Vysorix.exe" "%DIST_DIR%\Vysorix.exe"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Failed to copy Vysorix.exe
    exit /b %ERRORLEVEL%
)

:: ── 3. Bundle Qt6 runtime via windeployqt ──────────────────
echo ==^> [4/5] Bundling Qt6 runtime (windeployqt6)...
set WINDEPLOYQT=%UCRT_BIN%\windeployqt6.exe
if not exist "%WINDEPLOYQT%" set WINDEPLOYQT=%UCRT_BIN%\windeployqt.exe
if not exist "%WINDEPLOYQT%" (
    echo [ERROR] windeployqt not found in %UCRT_BIN%
    exit /b 1
)

set QT_PLUGIN_PATH=%UCRT_BIN%\..\share\qt6\plugins

"%WINDEPLOYQT%" ^
    --release ^
    --no-translations ^
    --no-compiler-runtime ^
    --no-opengl-sw ^
    "%DIST_DIR%\Vysorix.exe"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] windeployqt6 failed.
    exit /b %ERRORLEVEL%
)

:: ── 4. Bundle all UCRT64 runtime + transitive DLLs (bulk) ──
echo ==^> [4/5] Bundling UCRT64 runtime DLLs (bulk copy)...
for %%D in ("%UCRT_BIN%"\lib*.dll) do (
    copy /Y "%%D" "%DIST_DIR%\" >nul
)
:: Also grab zlib1.dll (doesn't start with "lib")
if exist "%UCRT_BIN%\zlib1.dll" copy /Y "%UCRT_BIN%\zlib1.dll" "%DIST_DIR%\" >nul
echo     Done bundling runtime DLLs.

:: Bundle D3DCompiler if present from UCRT (fallback to system)
if exist "%UCRT_BIN%\D3DCOMPILER_47.dll" (
    copy /Y "%UCRT_BIN%\D3DCOMPILER_47.dll" "%DIST_DIR%\D3DCOMPILER_47.dll" >nul
    echo     Copied D3DCOMPILER_47.dll
)

:: ── 5. Done ────────────────────────────────────────────────
echo.
echo ==^> [5/5] Packaging complete!
echo.
echo     Location : %DIST_DIR%\
echo     Artifact : Vysorix.exe
echo.
echo     You can now double-click Vysorix.exe from Windows Explorer.
echo     No terminal, no PATH, no MSYS2 required.
echo.
endlocal
