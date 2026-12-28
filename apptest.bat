@echo off
rem Builds zmora and checks what it does with a document, beyond the core tests:
rem without a window (screenshots and a report in out\selftest), and in a real window
rem with what the keyboard and the mouse bring (out\drive). The window is on screen
rem for a few seconds.
rem Usage: apptest.bat [Release^|Debug]
setlocal
cd /d "%~dp0"
call build.bat %~1
if errorlevel 1 exit /b 1
bin\zmora.exe --selftest out\selftest
if errorlevel 1 exit /b 1
bin\zmora.exe --drive out\drive
exit /b %errorlevel%
