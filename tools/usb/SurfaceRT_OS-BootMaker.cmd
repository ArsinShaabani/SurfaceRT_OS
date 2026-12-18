@echo off
setlocal
:: Auto-elevate to Administrator on Windows RT 8.1 / Windows 10 / 11
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0bootmaker.ps1"
if %errorlevel% neq 0 (
    echo.
    echo [!] BootMaker exited with code %errorlevel%.
    pause
)
