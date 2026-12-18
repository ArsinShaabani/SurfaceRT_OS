@echo off
setlocal EnableDelayedExpansion
title SurfaceRT_OS - 3-Second BCD FastBoot USB Maker (Native CMD)
color 0E

bcdedit /enum {current} >nul 2>&1
if %errorlevel% neq 0 (
    echo ========================================================================
    echo   [!] Administrator privileges required!
    echo   Right-click make-bcd-fastboot.cmd -^> "Run as administrator"
    echo ========================================================================
    pause
    exit /b 1
)

echo ========================================================================
echo   SurfaceRT_OS - 3-Second BCD FastBoot USB Setup (Windows RT / PC Safe)
echo ========================================================================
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
if not exist "%ROOT%\SRTOS\KERNEL.ELF" (
    echo [ERROR] %ROOT%\SRTOS\KERNEL.ELF not found!
    echo Please extract SurfaceRT_OS-USB-FILES.zip to %ROOT%\ first.
    pause
    exit /b 1
)

:: Locate Microsoft Surface 2 ARM32 bootarm.efi / bootmgfw.efi
set "MS_EFI="
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM" (
    if exist "%SystemRoot%\Boot\EFI\bootmgfw.efi" set "MS_EFI=%SystemRoot%\Boot\EFI\bootmgfw.efi"
)
if "!MS_EFI!"=="" if exist "%~dp0..\..\..\Surface2_BMR_Backup\EFI\Boot\bootarm.efi" (
    set "MS_EFI=%~dp0..\..\..\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"
)
if "!MS_EFI!"=="" if exist "%USERPROFILE%\.gemini\antigravity\scratch\Surface2_BMR_Backup\EFI\Boot\bootarm.efi" (
    set "MS_EFI=%USERPROFILE%\.gemini\antigravity\scratch\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"
)
if "!MS_EFI!"=="" if exist "C:\Surface2_BMR_Backup\EFI\Boot\bootarm.efi" (
    set "MS_EFI=C:\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"
)
if "!MS_EFI!"=="" (
    echo.
    echo Could not auto-find Surface 2 ARM32 bootarm.efi on this PC.
    set /p "MS_EFI=Paste full path to Surface 2 BMR EFI\Boot\bootarm.efi: "
    set "MS_EFI=!MS_EFI:"=!"
)
if not exist "!MS_EFI!" (
    echo [ERROR] File not found: !MS_EFI!
    pause
    exit /b 1
)

echo.
echo Using Microsoft ARM32 Stage 0: !MS_EFI!

if not exist "%ROOT%\EFI\SRTOS" mkdir "%ROOT%\EFI\SRTOS"
if not exist "%ROOT%\EFI\SRTOS\BOOTARM.EFI" (
    copy /y "%ROOT%\EFI\BOOT\BOOTARM.EFI" "%ROOT%\EFI\SRTOS\BOOTARM.EFI" >nul
)

if not exist "%ROOT%\EFI\Boot" mkdir "%ROOT%\EFI\Boot"
if not exist "%ROOT%\EFI\Microsoft\Boot" mkdir "%ROOT%\EFI\Microsoft\Boot"
copy /y "!MS_EFI!" "%ROOT%\EFI\Boot\bootarm.efi" >nul
copy /y "!MS_EFI!" "%ROOT%\bootmgr.efi" >nul
copy /y "!MS_EFI!" "%ROOT%\EFI\Microsoft\Boot\bootmgfw.efi" >nul

set "BCD=%ROOT%\EFI\Microsoft\Boot\BCD"
if exist "%BCD%" del /f /q "%BCD%" >nul 2>&1

bcdedit /createstore "%BCD%"
if %errorlevel% neq 0 (
    echo [ERROR] bcdedit /createstore failed!
    pause
    exit /b 1
)

bcdedit /store "%BCD%" /create {bootmgr} /d "SurfaceRT_OS FastBoot"
bcdedit /store "%BCD%" /set {bootmgr} device boot
bcdedit /store "%BCD%" /set {bootmgr} timeout 0
bcdedit /store "%BCD%" /set {bootmgr} nointegritychecks yes
bcdedit /store "%BCD%" /set {bootmgr} testsigning yes

set "NEW_GUID="
for /f "tokens=*" %%L in ('bcdedit /store "%BCD%" /create /d "SurfaceRT_OS" /application bootapp 2^>^&1') do (
    echo   %%L
    for /f "tokens=1-10" %%a in ("%%L") do (
        for %%t in (%%a %%b %%c %%d %%e %%f %%g %%h %%i %%j) do (
            echo %%t | findstr /r "^{[0-9a-fA-F-]*}$" >nul && set "NEW_GUID=%%t"
        )
    )
)
if "!NEW_GUID!"=="" (
    echo [ERROR] Could not create bootapp entry in USB BCD!
    pause
    exit /b 1
)

bcdedit /store "%BCD%" /set !NEW_GUID! device boot
bcdedit /store "%BCD%" /set !NEW_GUID! path \EFI\SRTOS\BOOTARM.EFI
bcdedit /store "%BCD%" /set !NEW_GUID! nointegritychecks yes
bcdedit /store "%BCD%" /set !NEW_GUID! testsigning yes
bcdedit /store "%BCD%" /set {bootmgr} default !NEW_GUID!
bcdedit /store "%BCD%" /set {bootmgr} displayorder !NEW_GUID!

echo.
echo ========================================================================
echo   SUCCESS! 3-Second BCD FastBoot USB ready on %ROOT%\
echo ========================================================================
echo   Stage 0: \EFI\Boot\bootarm.efi (Microsoft ARM32, 0s timeout)
echo   Stage 1: \EFI\SRTOS\BOOTARM.EFI (SurfaceRT_OS loader)
echo   Stage 2: \SRTOS\KERNEL.ELF
echo.
bcdedit /store "%BCD%" /enum all
echo.
pause
