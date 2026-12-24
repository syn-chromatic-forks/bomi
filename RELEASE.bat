@echo off
rem Makes a clean zip of the finished player for GitHub releases: build\release\Bomi-<version>-win64.zip
rem The version is the one in source\src\bomi\player\app.cpp, App::version(). 2.1.0 becomes 2.1.
rem Only the files listed here go in, never your settings or downloads.
setlocal enabledelayedexpansion
title Bomi release
cd /d "%~dp0"
set "OUT=bomi-build"
set "STAGE=build\release\Bomi"

if not exist "%OUT%\bomi.exe" goto notbuilt
if not exist "%OUT%\bomi-export.exe" goto notbuilt
if not exist "%OUT%\tools\7za.exe" goto notbuilt

rem build\work has the source that bomi.exe was built from
set "VER="
set "BUILT="
for /f tokens^=2^ delims^=^" %%a in ('findstr /r /c:"return .[0-9][0-9]*\.[0-9][0-9]*\.[0-9]" "source\src\bomi\player\app.cpp"') do set "VER=%%a"
for /f tokens^=2^ delims^=^" %%a in ('findstr /r /c:"return .[0-9][0-9]*\.[0-9][0-9]*\.[0-9]" "build\work\src\bomi\player\app.cpp"') do set "BUILT=%%a"
if not defined VER goto badversion
if not "!VER!"=="!BUILT!" goto oldbuild
if "!VER:~-2!"==".0" set "VER=!VER:~0,-2!"
echo Bomi !VER!
set "ZIP=build\release\Bomi-!VER!-win64.zip"

echo Collecting the files...
if exist "%STAGE%" rmdir /s /q "%STAGE%"
if exist "%STAGE%" goto failed
mkdir "%STAGE%" || goto failed
copy /y "%OUT%\bomi.exe" "%STAGE%\" >nul || goto failed
copy /y "%OUT%\bomi-export.exe" "%STAGE%\" >nul || goto failed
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
echo On GitHub: tag v!VER!, title Bomi !VER!. Push the commit you built it from first.
explorer /select,"%~dp0!ZIP!"
pause
exit /b 0

:notbuilt
echo The player in %OUT% is missing or incomplete. Run BUILD.bat first.
pause
exit /b 1

:badversion
echo Could not find the version in source\src\bomi\player\app.cpp.
pause
exit /b 1

:oldbuild
echo The source is version !VER!, but the finished player is !BUILT!. Run BUILD.bat first.
pause
exit /b 1

:failed
echo.
echo The release FAILED. Close Bomi and try again. The message above says more, if there is one.
pause
exit /b 1
