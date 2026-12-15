@echo off
rem Copyright (C) 2026 Dmitriy Ivashin
rem SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
rem Double-click: write the ZCU104 Android 17 SD-card image in this folder to an SD card.
rem Asks for Administrator rights (needed to write a whole disk), then which card to write.
net session >nul 2>&1
if errorlevel 1 (
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0a17_sd_write.ps1" %*
echo.
pause