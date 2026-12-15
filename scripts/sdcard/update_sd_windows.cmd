@echo off
rem Double-click: update an Android 17 SD card (written once with write_sd_windows.cmd) with the images in this
rem folder: boot, vendor_boot, super by default; asks whether to erase user data too.
rem Other parts from a command prompt: update_sd_windows.cmd -Parts all   (or e.g. -Parts bootbin)
net session >nul 2>&1
if errorlevel 1 (
    if "%~1"=="" (
        powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
    ) else (
        powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0' -ArgumentList '%*'"
    )
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0a17_sd_update.ps1" %*
echo.
pause
