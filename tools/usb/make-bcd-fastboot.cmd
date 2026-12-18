@echo off
setlocal EnableDelayedExpansion
title SurfaceRT_OS v4.2.3 - Bootable USB & UEFI One-Shot Setup (Windows RT Safe)
color 0E

bcdedit /enum {current} >nul 2>&1
if !errorlevel! neq 0 (
    echo ========================================================================
    echo   [!] Administrator privileges required!
    echo   Right-click make-bcd-fastboot.cmd -^> "Run as administrator"
    echo ========================================================================
    pause
    exit /b 1
)

set "SRCDIR=%~dp0"
if "%SRCDIR:~-1%"=="\" set "SRCDIR=%SRCDIR:~0,-1%"
if not exist "%SRCDIR%\SRTOS\KERNEL.ELF" (
    if exist "%SRCDIR%\..\SRTOS\KERNEL.ELF" set "SRCDIR=%SRCDIR%\.."
)

echo ========================================================================
echo   SurfaceRT_OS v4.2.3 - Bootable USB ^& UEFI One-Shot Setup
echo ========================================================================
echo   TIP: For ~3-second FastBoot on Surface 2, use Option [1] in
echo        SurfaceRT_OS-BootMaker.cmd (internal 4 GB FAT32 R:\ partition).
echo        This tool prepares/repairs a direct UEFI FAT32 USB stick.
echo.
echo Detected drives:
wmic logicaldisk get caption,volumename,filesystem,drivetype,size 2>nul | findstr /r /v "^$"
echo   (DriveType 2 = USB Removable, 3 = Local Disk)
echo.

set "USB_DRV="
set /p "USB_DRV=Enter your FAT32 USB drive letter (e.g. D or E): "
set "USB_DRV=%USB_DRV::=%"
set "USB_DRV=%USB_DRV:\=%"
if "%USB_DRV%"=="" (
    echo [ERROR] No drive letter entered.
    pause
    exit /b 1
)
set "ROOT=%USB_DRV%:"
if not exist "%ROOT%\" (
    echo [ERROR] Drive %ROOT%\ does not exist!
    pause
    exit /b 1
)

:: Copy fresh SurfaceRT_OS files if running from an extracted folder outside the USB
if exist "%SRCDIR%\SRTOS\KERNEL.ELF" (
    if /i not "%SRCDIR%"=="%ROOT%" (
        echo Copying fresh SurfaceRT_OS files from %SRCDIR% to %ROOT%\ ...
        if not exist "%ROOT%\EFI\BOOT" mkdir "%ROOT%\EFI\BOOT"
        if not exist "%ROOT%\EFI\SRTOS" mkdir "%ROOT%\EFI\SRTOS"
        if exist "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" (
            copy /y "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" "%ROOT%\EFI\SRTOS\BOOTARM.EFI" >nul
            copy /y "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" "%ROOT%\EFI\BOOT\BOOTARM.EFI" >nul
        ) else if exist "%SRCDIR%\EFI\BOOT\BOOTARM.EFI" (
            copy /y "%SRCDIR%\EFI\BOOT\BOOTARM.EFI" "%ROOT%\EFI\SRTOS\BOOTARM.EFI" >nul
            copy /y "%SRCDIR%\EFI\BOOT\BOOTARM.EFI" "%ROOT%\EFI\BOOT\BOOTARM.EFI" >nul
        )
        xcopy /e /i /y /q "%SRCDIR%\SRTOS" "%ROOT%\SRTOS" >nul
        if exist "%SRCDIR%\ROMS" xcopy /e /i /y /q "%SRCDIR%\ROMS" "%ROOT%\ROMS" >nul
        if exist "%SRCDIR%\FIRMWARE" xcopy /e /i /y /q "%SRCDIR%\FIRMWARE" "%ROOT%\FIRMWARE" >nul
        if exist "%SRCDIR%\SERVICES" xcopy /e /i /y /q "%SRCDIR%\SERVICES" "%ROOT%\SERVICES" >nul
    )
)

if not exist "%ROOT%\SRTOS\KERNEL.ELF" (
    echo [ERROR] %ROOT%\SRTOS\KERNEL.ELF not found!
    echo Please extract SurfaceRT_OS-USB-FILES.zip to %ROOT%\ first.
    pause
    exit /b 1
)

:: Self-heal USB if an older script copied Microsoft bootmgfw.efi over EFI\BOOT\BOOTARM.EFI
if not exist "%ROOT%\EFI\SRTOS" mkdir "%ROOT%\EFI\SRTOS"
if not exist "%ROOT%\EFI\BOOT" mkdir "%ROOT%\EFI\BOOT"
if exist "%ROOT%\EFI\SRTOS\BOOTARM.EFI" (
    copy /y "%ROOT%\EFI\SRTOS\BOOTARM.EFI" "%ROOT%\EFI\BOOT\BOOTARM.EFI" >nul
) else if exist "%ROOT%\EFI\BOOT\BOOTARM.EFI" (
    copy /y "%ROOT%\EFI\BOOT\BOOTARM.EFI" "%ROOT%\EFI\SRTOS\BOOTARM.EFI" >nul
)
if exist "%ROOT%\EFI\Microsoft\Boot\BCD" del /f /q "%ROOT%\EFI\Microsoft\Boot\BCD" >nul 2>&1
if exist "%ROOT%\bootmgr.efi" del /f /q "%ROOT%\bootmgr.efi" >nul 2>&1

echo.
echo [OK] Direct UEFI USB stick ready on %ROOT%\
echo      Loader : %ROOT%\EFI\BOOT\BOOTARM.EFI (and \EFI\SRTOS\BOOTARM.EFI)
echo      Kernel : %ROOT%\SRTOS\KERNEL.ELF
echo.

set "REG_USB="
set /p "REG_USB=Register one-shot UEFI BootNext entry for %ROOT%\ and reboot now? [Y/N]: "
if /i not "%REG_USB%"=="Y" (
    pause
    exit /b 0
)

:: Remove any old "SurfaceRT_OS USB" firmware entry
set "OLD_USB="
set "CUR_ID="
for /f "tokens=1,2*" %%A in ('bcdedit /enum firmware 2^>nul') do (
    if /i "%%A"=="identifier" set "CUR_ID=%%B"
    if /i "%%A"=="description" if /i "%%B %%C"=="SurfaceRT_OS USB" set "OLD_USB=!CUR_ID!"
)
if not "!OLD_USB!"=="" (
    if /i not "!OLD_USB!"=="{bootmgr}" if /i not "!OLD_USB!"=="{fwbootmgr}" (
        bcdedit /set {fwbootmgr} displayorder !OLD_USB! /remove >nul 2>&1
        bcdedit /delete !OLD_USB! /f >nul 2>&1
    )
)

set "USB_GUID="
for /f "tokens=*" %%L in ('bcdedit /copy {bootmgr} /d "SurfaceRT_OS USB" 2^>^&1') do (
    echo   %%L
    for /f "tokens=2 delims={}" %%G in ("%%L") do (
        echo {%%G}| findstr /r "^{[0-9a-fA-F][0-9a-fA-F]*-[0-9a-fA-F-]*}$" >nul && set "USB_GUID={%%G}"
    )
)
if "!USB_GUID!"=="" (
    echo [ERROR] bcdedit /copy {bootmgr} failed!
    pause
    exit /b 1
)

bcdedit /set !USB_GUID! device partition=%ROOT%
bcdedit /set !USB_GUID! path \EFI\SRTOS\BOOTARM.EFI
bcdedit /set {fwbootmgr} displayorder !USB_GUID! /addlast
bcdedit /set {fwbootmgr} displayorder {bootmgr} /addfirst
bcdedit /set {fwbootmgr} bootsequence !USB_GUID!
if !errorlevel! neq 0 (
    echo [ERROR] Failed to set UEFI BootNext!
    pause
    exit /b 1
)

echo.
echo Rebooting into %ROOT%\EFI\SRTOS\BOOTARM.EFI in 3 seconds (next reboot = Windows RT)...
shutdown /r /t 3
pause
exit /b 0
