@echo off
setlocal
set PATH=C:\Ruby40-x64\msys64\ucrt64\bin;%PATH%

echo ==^> Configuring CMake...
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%

echo ==^> Building Vysorix...
cmake --build build
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%

echo ==^> Running Tests...
ctest --test-dir build --output-on-failure
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%

echo ==^> Build Successful!
endlocal
