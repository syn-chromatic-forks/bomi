@echo off
rem Measures how fast this PC can export. Drag a video onto this file.
title Bomi export test
cd /d "%~dp0"
if "%~1"=="" (
    echo Drag a video onto EXPORT_TEST.bat.
    pause
    exit /b 1
)
if not exist "bomi-build\bomi.exe" (
    echo Run BUILD.bat first.
    pause
    exit /b 1
)
echo Close Bomi and other programs. This takes a few minutes...
start /wait "" "bomi-build\bomi.exe" --export-test "%~1" "%~dp0build\export-test"
type "build\export-test\result.txt"
echo.
echo The videos and result.txt are in build\export-test
pause
