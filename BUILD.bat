@echo off
rem Builds Bomi into bomi-build. Double-click it.
rem   BUILD.bat          build what is missing or changed
rem   BUILD.bat deps     only the dependencies
rem   BUILD.bat force    everything again from scratch
title Building Bomi
cd /d "%~dp0"
call "scripts\find-msys2.bat"
if errorlevel 1 goto failed
set MSYSTEM=UCRT64
set CHERE_INVOKING=1
if not exist "build\logs" mkdir "build\logs"
"%MSYS2%\usr\bin\bash.exe" -lc "set -o pipefail; bash scripts/build.sh %1 2>&1 | tee build/logs/build.log"
if errorlevel 1 goto failed
echo.
echo Finished: %~dp0bomi-build\bomi.exe
pause
exit /b 0

:failed
echo.
echo The build FAILED. The log is build\logs\build.log
pause
exit /b 1
