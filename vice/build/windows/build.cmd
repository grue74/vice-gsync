@echo off
rem build.cmd - build the GTK3 VICE of vice-gsync on Windows
rem
rem Needs MSYS2 (https://www.msys2.org), installed in C:\msys64 or set
rem MSYS2_ROOT to its folder. Runs build.sh next to this file in the MSYS2
rem MINGW64 shell; all options go to it:
rem
rem   build.cmd --deps      first time: install the MSYS2 build packages too
rem   build.cmd             later, e.g. after git pull
rem   build.cmd --help      all options
rem
rem The result: vice\out\windows\GTK3VICE-3.10-local-win64\bin\x64sc.exe

setlocal
if "%MSYS2_ROOT%"=="" set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    echo MSYS2 not found in %MSYS2_ROOT%.
    echo Install it from https://www.msys2.org or set MSYS2_ROOT to its folder.
    exit /b 1
)

rem the vice folder (two up from this script); the MSYS2 shell starts there
cd /d "%~dp0..\.."
set "MSYSTEM=MINGW64"
set "CHERE_INVOKING=1"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "./build/windows/build.sh %*"
set "rc=%ERRORLEVEL%"
endlocal & exit /b %rc%
