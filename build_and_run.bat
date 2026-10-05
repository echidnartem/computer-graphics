@echo off
setlocal

cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe was not found. Install Visual Studio with C++ tools.
    exit /b 1
)

for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT (
    echo ERROR: Visual Studio was not found.
    exit /b 1
)

call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64
if errorlevel 1 exit /b 1

if not defined VULKAN_SDK (
    for /f "tokens=2,*" %%A in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v VULKAN_SDK 2^>nul ^| find "VULKAN_SDK"') do set "VULKAN_SDK=%%B"
)
if not defined VULKAN_SDK (
    echo ERROR: VULKAN_SDK is not configured. Install the Vulkan SDK and reopen this script.
    exit /b 1
)

set "PATH=%VULKAN_SDK%\Bin;%PATH%"
where glslc >nul 2>nul
if errorlevel 1 (
    echo ERROR: glslc was not found in %VULKAN_SDK%\Bin.
    exit /b 1
)

echo [1/3] Configuring...
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
if errorlevel 1 exit /b 1

echo [2/3] Building...
cmake --build build --parallel
if errorlevel 1 exit /b 1

if /i "%~1"=="--build-only" (
    echo Build completed successfully.
    exit /b 0
)

echo [3/3] Running...
"%CD%\build\vulkan-starter-app.exe"
