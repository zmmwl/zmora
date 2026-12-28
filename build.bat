@echo off
rem Builds zmora with the CMake and Ninja bundled with Visual Studio.
rem Usage: build.bat [Release^|Debug]
setlocal
cd /d "%~dp0"

set "OLDCP="
for /f "tokens=2 delims=:" %%c in ('chcp') do set "OLDCP=%%c"
rem CMake probes cl.exe's /showIncludes prefix when configuring, and Ninja later matches
rem that prefix byte for byte to learn the header dependencies. Localized MSVC output
rem (zh-CN and others) is UTF-8; under a legacy console code page the probe is garbled
rem and header edits silently stop triggering rebuilds. So build under a UTF-8 console.
chcp 65001 >nul

set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSROOT="
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do if not defined VSROOT set "VSROOT=%%i"
  if not defined VSROOT (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do if not defined VSROOT set "VSROOT=%%i"
  )
)

if not defined VSROOT (
  echo [zmora] Visual Studio or Build Tools with the C++ workload were not found.
  call :restore_console
  exit /b 1
)

call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo [zmora] vcvars64.bat failed under "%VSROOT%".
  call :restore_console
  exit /b 1
)

rem English toolchain output wherever the English resources are installed.
set "VSLANG=1033"

set "CMAKE_EXT=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake"
rem Always prefer the toolchain's own copy: other programs on PATH ship cmake.exe and
rem ninja.exe launchers that may be broken.
set "PATH=%CMAKE_EXT%\CMake\bin;%CMAKE_EXT%\Ninja;%PATH%"
cmake --version >nul 2>nul
if errorlevel 1 (
  echo [zmora] The CMake bundled with Visual Studio did not run.
  call :restore_console
  exit /b 1
)

set "HAVE="
if exist "build\config.txt" set /p HAVE=<"build\config.txt"
if not "%HAVE%"=="%CONFIG%" (
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% -DZMORA_BUILD_APP=ON
  if errorlevel 1 (
    call :restore_console
    exit /b 1
  )
  >"build\config.txt" echo %CONFIG%
)

cmake --build build -- --quiet
set "RC=%errorlevel%"
call :restore_console
exit /b %RC%

:restore_console
if defined OLDCP chcp %OLDCP% >nul
exit /b 0
