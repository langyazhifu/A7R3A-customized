@echo off
REM Pull /tmp_bt/addon.log from the camera and highlight SA / EV Hold / SD config lines.
REM Place in expanded-menu/ next to test.ps1.

net session >nul 2>&1
if errorlevel 1 (
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b 0
)

color 0B
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0test.ps1" -Log
echo.
echo === SA / EV Dial / Config lines in build\last.log ===
if exist "%~dp0build\last.log" findstr /C:"SA_" /C:"SDK_A7R3A_PORT_ALIVE" /C:"SDK_EVDIAL" /C:"SDK_CFG" /C:"SDK_LUT_SEL" "%~dp0build\last.log"
echo.
pause
color 07
