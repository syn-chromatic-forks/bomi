@echo off
rem Runs Bomi and writes a detailed log to build\logs.
rem   DEBUG.bat          log only
rem   DEBUG.bat gdb      in the debugger, with a backtrace if it crashes
title Bomi debug
cd /d "%~dp0"
if not exist "build\bomi-console.exe" (
    echo Run BUILD.bat first.
    pause
    exit /b 1
)
if not exist "build\logs" mkdir "build\logs"
echo Close any other Bomi first. Do what goes wrong, then close Bomi.
rem it has to run next to the skins, so it is there only while debugging
copy /y "build\bomi-console.exe" "bomi-build\" >nul
if /i "%~1"=="gdb" goto gdb
cd bomi-build
bomi-console.exe --debug --log-level trace > "..\build\logs\bomi-run.txt" 2>&1
del bomi-console.exe
echo The log is build\logs\bomi-run.txt
pause
exit /b 0

:gdb
call "scripts\find-msys2.bat"
if errorlevel 1 (del "bomi-build\bomi-console.exe" & exit /b 1)
set MSYSTEM=UCRT64
set CHERE_INVOKING=1
"%MSYS2%\usr\bin\bash.exe" -lc "bash scripts/debug-gdb.sh 2>&1 | tee build/logs/gdb.log"
del "bomi-build\bomi-console.exe"
echo The log is build\logs\gdb.log
pause
