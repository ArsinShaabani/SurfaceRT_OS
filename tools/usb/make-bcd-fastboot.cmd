@echo off
setlocal EnableDelayedExpansion
title SurfaceRT_OS v4.3.0 - True 3-Second FastBoot USB Maker (Windows RT / PC Safe)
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
echo   SurfaceRT_OS v4.3.0 - True 3-Second FastBoot USB Setup
echo ========================================================================
echo   Uses the exact same signed Stage 0 + BCD + BootApp chain as Tegra
echo   Jailbreak USB (zero 7-minute UEFI stall; zero bcdedit /bootapp errors!).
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

:: Copy fresh SurfaceRT_OS v4.3.0 files if running from an extracted folder
if exist "%SRCDIR%\SRTOS\KERNEL.ELF" (
    if /i not "%SRCDIR%"=="%ROOT%" (
        echo Copying SurfaceRT_OS v4.3.0 files from %SRCDIR% to %ROOT%\ ...
        if not exist "%ROOT%\EFI\BOOT" mkdir "%ROOT%\EFI\BOOT"
        if not exist "%ROOT%\EFI\SRTOS" mkdir "%ROOT%\EFI\SRTOS"
        if exist "%SRCDIR%\EFI\SRTOS\BOOTAPP.EFI" copy /y "%SRCDIR%\EFI\SRTOS\BOOTAPP.EFI" "%ROOT%\EFI\SRTOS\BOOTAPP.EFI" >nul
        if exist "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" copy /y "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" "%ROOT%\EFI\SRTOS\BOOTARM.EFI" >nul
        xcopy /e /i /y /q "%SRCDIR%\SRTOS" "%ROOT%\SRTOS" >nul
        if exist "%SRCDIR%\ROMS" xcopy /e /i /y /q "%SRCDIR%\ROMS" "%ROOT%\ROMS" >nul
        if exist "%SRCDIR%\FIRMWARE" xcopy /e /i /y /q "%SRCDIR%\FIRMWARE" "%ROOT%\FIRMWARE" >nul
        if exist "%SRCDIR%\SERVICES" xcopy /e /i /y /q "%SRCDIR%\SERVICES" "%ROOT%\SERVICES" >nul
    )
)

if not exist "%ROOT%\EFI\SRTOS\BOOTAPP.EFI" (
    echo [ERROR] %ROOT%\EFI\SRTOS\BOOTAPP.EFI not found!
    echo Please extract SurfaceRT_OS v4.3.0 USB-FILES.zip first.
    pause
    exit /b 1
)
if not exist "%ROOT%\SRTOS\FASTBOOT.BCD" (
    echo [ERROR] %ROOT%\SRTOS\FASTBOOT.BCD not found!
    pause
    exit /b 1
)

:: Locate local Microsoft-signed ARM32 bootmgfw.efi / bootarm.efi
set "MS_EFI="
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM" (
    if exist "%SystemRoot%\Boot\EFI\bootmgfw.efi" set "MS_EFI=%SystemRoot%\Boot\EFI\bootmgfw.efi"
)
if "!MS_EFI!"=="" if exist "%SRCDIR%\Tegra_Jailbreak_USB\efi\boot\bootarm.efi" (
    set "MS_EFI=%SRCDIR%\Tegra_Jailbreak_USB\efi\boot\bootarm.efi"
)
if "!MS_EFI!"=="" if exist "%~dp0..\..\..\Tegra_Jailbreak_USB\efi\boot\bootarm.efi" (
    set "MS_EFI=%~dp0..\..\..\Tegra_Jailbreak_USB\efi\boot\bootarm.efi"
)
if "!MS_EFI!"=="" (
    echo.
    echo Could not auto-find Microsoft ARM32 bootmgfw.efi / bootarm.efi on this PC.
    set /p "MS_EFI=Paste full path to Surface 2 bootarm.efi (or run this on Surface 2): "
    set "MS_EFI=!MS_EFI:"=!"
)
if not exist "!MS_EFI!" (
    echo [ERROR] File not found: !MS_EFI!
    pause
    exit /b 1
)

echo.
echo Installing True 3-Second FastBoot chain on %ROOT%\ ...
echo   Stage 0 (Signed): !MS_EFI!
if not exist "%ROOT%\EFI\Boot" mkdir "%ROOT%\EFI\Boot"
if not exist "%ROOT%\EFI\Microsoft\Boot" mkdir "%ROOT%\EFI\Microsoft\Boot"
if not exist "%ROOT%\EFI\Microsoft\Boot\Fonts" mkdir "%ROOT%\EFI\Microsoft\Boot\Fonts"

copy /y "!MS_EFI!" "%ROOT%\EFI\Boot\bootarm.efi" >nul
copy /y "!MS_EFI!" "%ROOT%\EFI\Microsoft\Boot\bootmgfw.efi" >nul
copy /y "%ROOT%\SRTOS\FASTBOOT.BCD" "%ROOT%\EFI\Microsoft\Boot\BCD" >nul
if exist "%SystemRoot%\Boot\Fonts\segoe_slboot.ttf" copy /y "%SystemRoot%\Boot\Fonts\segoe_slboot.ttf" "%ROOT%\EFI\Microsoft\Boot\Fonts\" >nul
if exist "%SystemRoot%\Boot\Fonts\wgl4_boot.ttf" copy /y "%SystemRoot%\Boot\Fonts\wgl4_boot.ttf" "%ROOT%\EFI\Microsoft\Boot\Fonts\" >nul

echo.
echo ========================================================================
echo   SUCCESS! True 3-Second FastBoot USB ready on %ROOT%\
echo ========================================================================
echo   Stage 0: %ROOT%\EFI\Boot\bootarm.efi         (Microsoft-signed, ~1s!)
echo   BCD    : %ROOT%\EFI\Microsoft\Boot\BCD       (0s timeout, BootApp)
echo   Stage 1: %ROOT%\EFI\SRTOS\BOOTAPP.EFI        (SurfaceRT_OS BootApp)
echo   Stage 2: %ROOT%\SRTOS\KERNEL.ELF
echo.

if /i "%PROCESSOR_ARCHITECTURE%"=="ARM" (
    set "NOWUSB="
    set /p "NOWUSB=Reboot from USB right now using UEFI BootNext? [Y/N]: "
    if /i "!NOWUSB!"=="Y" (
        set "USBID="
        set "CUR_ID="
        for /f "tokens=1-2" %%a in ('bcdedit /enum firmware 2^>nul') do (
            set "ID=%%b"
            if "!ID:~0,1!"=="{" set "CUR_ID=%%b"
            if /i "%%b"=="USB" set "USBID=!CUR_ID!"
            if /i "%%b"=="Universal" set "USBID=!CUR_ID!"
        )
        if not "!USBID!"=="" (
            bcdedit /set {fwbootmgr} bootsequence !USBID!
            if !errorlevel! equ 0 (
                echo Rebooting into USB in 3 seconds...
                shutdown /r /t 3
                exit /b 0
            )
        )
        echo [INFO] Hold Volume-Down + Power to boot from USB.
    )
)
pause
exit /b 0
