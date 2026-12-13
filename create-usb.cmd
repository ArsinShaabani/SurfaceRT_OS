@echo off
title SurfaceRT_OS Bootable USB Creator
setlocal
cd /d "%~dp0"

set "PYCMD="
where py >nul 2>nul
if not errorlevel 1 set "PYCMD=py -3"
if not defined PYCMD (
    where python >nul 2>nul
    if not errorlevel 1 (
        python --version >nul 2>nul
        if not errorlevel 1 set "PYCMD=python"
    )
)
if not defined PYCMD (
    if exist "%LOCALAPPDATA%\Programs\Python\Python312\python.exe" set "PYCMD=%LOCALAPPDATA%\Programs\Python\Python312\python.exe"
)
if not defined PYCMD (
    echo Python 3 not found. Install Python 3 from https://www.python.org
    pause
    exit /b 1
)

if exist "tools\usb\srtos_usb_creator.py" (
    %PYCMD% tools\usb\srtos_usb_creator.py %*
) else (
    %PYCMD% srtos_usb_creator.py %*
)
endlocal
