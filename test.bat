@echo off
rem Builds zmora and runs the core test suite with the Windows toolchain.
rem Usage: test.bat [Release^|Debug] [case-name-filter]
setlocal
cd /d "%~dp0"
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"
call build.bat %CONFIG%
if errorlevel 1 exit /b 1
bin\zmora_tests.exe tests\data %2
exit /b %errorlevel%
