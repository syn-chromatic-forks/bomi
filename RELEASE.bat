@echo off
rem Makes a clean zip of the finished player for GitHub releases: build\release\Bomi-<version>-win64.zip
rem   RELEASE.bat          asks for the version
rem   RELEASE.bat 1.0      uses that version
rem Only the files listed here go in, never your settings or downloads.
setlocal enabledelayedexpansion
title Bomi release
cd /d "%~dp0"
set "OUT=bomi-build"
set "STAGE=build\release\Bomi"

if not exist "%OUT%\bomi.exe" goto notbuilt
if not exist "%OUT%\tools\7za.exe" goto notbuilt

set "VER=%~1"
if not defined VER set /p "VER=Version (for example 1.0): "
if not defined VER goto badversion
set "BAD="
for /f "delims=0123456789.-abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ" %%a in ("!VER!") do set "BAD=1"
if defined BAD goto badversion
set "ZIP=build\release\Bomi-!VER!-win64.zip"

echo Collecting the files...
if exist "%STAGE%" rmdir /s /q "%STAGE%"
if exist "%STAGE%" goto failed
mkdir "%STAGE%" || goto failed
copy /y "%OUT%\bomi.exe" "%STAGE%\" >nul || goto failed
for %%d in (skins imports shaders translations QtQuick QtQuick.2 tools) do (
    if not exist "%OUT%\%%d" goto notbuilt
    robocopy "%OUT%\%%d" "%STAGE%\%%d" /e /njh /njs /ndl /nfl /np >nul
    if errorlevel 8 goto failed
)
for %%f in (COPYING.txt GPL.txt MPL.txt CREDITS.txt ICON-AUTHORS.txt ICON-COPYING.txt) do copy /y "source\%%f" "%STAGE%\" >nul || goto failed
rem default settings: keep the configuration next to bomi.exe
(
    echo [app]
    echo use-local-config=true
    echo.
    echo [global]
    echo use-local-config=true
) > "%STAGE%\bomi.ini"

echo Compressing...
if exist "!ZIP!" del "!ZIP!"
"%OUT%\tools\7za.exe" a -tzip -mx=9 -bso0 "!ZIP!" ".\%STAGE%" || goto failed
rmdir /s /q "%STAGE%"
for %%z in ("!ZIP!") do set /a MB=%%~zz / 1048576
echo.
echo Ready: !ZIP! (!MB! MB)
echo Tag the commit you built it from, so people can find the matching source.
explorer /select,"%~dp0!ZIP!"
pause
exit /b 0

:notbuilt
echo The player in %OUT% is missing or incomplete. Run BUILD.bat first.
pause
exit /b 1

:badversion
echo Use only letters, digits, dots and dashes in the version.
pause
exit /b 1

:failed
echo.
echo The release FAILED. Close Bomi and try again. The message above says more, if there is one.
pause
exit /b 1
