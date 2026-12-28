@echo off
REM One-click injector for the Shoot-Assist build (V1.80+SA2: ABCDF + SA1).
REM Place this file in expanded-menu/ next to test.ps1 and the stock injector.
REM Pure RAM injection: never writes flash. Unplug battery ~10s to restore stock.

net session >nul 2>&1
if errorlevel 1 (
    echo [*] Administrator rights are required - requesting UAC elevation...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    if errorlevel 1 (
        echo [!] Elevation failed or was cancelled.
        echo     Right-click this file and choose "Run as administrator".
        pause
        exit /b 1
    )
    exit /b 0
)

color 0A
cd /d "%~dp0"
title A7R3A Expanded Menu V1.80+SA2 (DOF+ / Focus AB / Timed BULB / Bracket / Interval / EV Hold / SD Config)

set "SA_SO=%~dp0build\addon_lut_sa.so"
if not exist "%SA_SO%" (
    if exist "%~dp0dist\addon_lut_sa.so" set "SA_SO=%~dp0dist\addon_lut_sa.so"
)
if not exist "%SA_SO%" (
    if exist "%~dp0addon_lut_sa.so" set "SA_SO=%~dp0addon_lut_sa.so"
)
if not exist "%SA_SO%" (
    echo [!] Cannot find addon_lut_sa.so in build\ or in this folder.
    echo     Put addon_lut_sa.so into build\addon_lut_sa.so and re-run.
    pause
    exit /b 2
)

echo Starting Shoot-Assist SA2 injection... (log: inject-log.txt)
echo   so     : %SA_SO%
echo   kmod   : %~dp0dist\a7r3_fl4_r3a.ko (A7R3A ABI v3, RAM only)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0test.ps1" -OneClick -So "%SA_SO%" -Kmod "%~dp0dist\a7r3_fl4_r3a.ko"
set RC=%errorlevel%
if not "%RC%"=="0" color 0C
echo.
echo ----------------------------------------------------------
if "%RC%"=="0" echo   OK - press MENU, 7th tab menu: page 4 (shoot) / page 5 (EV Hold + SD config)
if "%RC%"=="1" echo   FAILED (1) - injection error (if camera already injected: run stock Quit script or pull battery ~10s)
if "%RC%"=="2" echo   FAILED (2) - camera not detected
if "%RC%"=="3" echo   FAILED (3) - camera USB mode is not Mass Storage
if "%RC%"=="4" echo   FAILED (4) - camera model is not ILCE-7RM3A
if "%RC%"=="5" echo   FAILED (5) - Python 3.8+ not found
echo   log file: %~dp0inject-log.txt
echo ----------------------------------------------------------
echo.
pause
color 07
