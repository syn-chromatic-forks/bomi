@echo off
rem Finds MSYS2 and sets MSYS2 to its folder. Looks in this order:
rem  1. the MSYS2_ROOT environment variable
rem  2. next to this repo and in every folder above it (msys64, msys2)
rem  3. the MSYS2 installer's registry entry
rem  4. the usual places on every drive, Scoop
rem  5. asks, and remembers the answer in build\msys2-path.txt
set "MSYS2="
if defined MSYS2_ROOT call :try "%MSYS2_ROOT%"
if defined MSYS2 goto found
if exist "%~dp0..\build\msys2-path.txt" for /f "usebackq delims=" %%p in ("%~dp0..\build\msys2-path.txt") do call :try "%%p"
if defined MSYS2 goto found

for %%i in ("%~dp0..") do set "DIR=%%~fi"
:up
call :try "%DIR%\msys64"
call :try "%DIR%\msys2"
if defined MSYS2 goto found
set "LAST=%DIR%"
for %%i in ("%DIR%\..") do set "DIR=%%~fi"
if not "%DIR%"=="%LAST%" goto up

for %%h in (HKCU HKLM) do for /f "tokens=2,*" %%a in ('reg query "%%h\Software\Microsoft\Windows\CurrentVersion\Uninstall" /s /v InstallLocation 2^>nul ^| findstr /i "msys"') do call :try "%%b"
if defined MSYS2 goto found
for %%d in (C D E F G) do for %%n in (msys64 msys2 tools\msys64 dev\msys64) do call :try "%%d:\%%n"
call :try "%USERPROFILE%\scoop\apps\msys2\current"
if defined MSYS2 goto found

echo MSYS2 was not found. Install it from https://www.msys2.org
echo or type the folder it is in, for example D:\tools\msys64
set "ANSWER="
set /p "ANSWER=MSYS2 folder: "
if not defined ANSWER exit /b 1
call :try "%ANSWER%"
if not defined MSYS2 (
    echo There is no MSYS2 in that folder.
    exit /b 1
)
if not exist "%~dp0..\build" mkdir "%~dp0..\build"
> "%~dp0..\build\msys2-path.txt" echo %MSYS2%

:found
echo Using MSYS2 in %MSYS2%
exit /b 0

:try
rem pacman.exe tells it apart from Git for Windows
if defined MSYS2 exit /b 0
if exist "%~1\usr\bin\bash.exe" if exist "%~1\usr\bin\pacman.exe" set "MSYS2=%~f1"
exit /b 0
