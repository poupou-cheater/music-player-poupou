@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

set "CUR_VER=1.0.0"
for /f "tokens=2 delims==" %%A in ('findstr /C:"APP_VERSION" "src\library\Models.hpp"') do set "RAW_VER=%%A"
if defined RAW_VER (
    for /f "tokens=1 delims=;" %%B in ("!RAW_VER!") do set "CUR_VER=%%~B"
    set "CUR_VER=!CUR_VER: =!"
    set "CUR_VER=!CUR_VER:"=!"
)

set "VERSION=%~1"
if "%VERSION%"=="" (
    set /p VERSION="Version a publier en latest (actuelle: %CUR_VER%, ex: 1.4.3) [Entree = %CUR_VER%]: "
)
if "%VERSION%"=="" set "VERSION=%CUR_VER%"

set "CLEAN_VER=%VERSION%"
if /i "%VERSION:~0,1%"=="v" set "CLEAN_VER=%VERSION:~1%"

echo.
echo === [1/2] Build Release v%CLEAN_VER% ===
call "%~dp0package_release.bat" "%CLEAN_VER%"
if errorlevel 1 (
    echo Erreur lors de package_release.bat !
    if "%~1"=="" pause
    exit /b 1
)

echo.
echo === [2/2] Publication GitHub Release latest (v%CLEAN_VER% + StreamPulse.exe) ===
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\publish_release.ps1" -Version "%CLEAN_VER%" -ExePath "build\Release\StreamPulse.exe"
if errorlevel 1 (
    echo Erreur lors de la publication GitHub Release !
    if "%~1"=="" pause
    exit /b 1
)

echo.
if "%~1"=="" pause
endlocal
