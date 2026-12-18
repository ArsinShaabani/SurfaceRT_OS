@echo off
setlocal EnableDelayedExpansion
title SurfaceRT_OS v4.2.3 Smart Dual-Boot Maker (Windows RT 8.1 Native CMD)
color 0B

:: Check Administrator cleanly using bcdedit (zero PowerShell, zero infinite loop!)
bcdedit /enum {current} >nul 2>&1
if !errorlevel! neq 0 (
    echo ========================================================================
    echo   [!] Administrator privileges required!
    echo   Right-click SurfaceRT_OS-BootMaker.cmd -^> "Run as administrator"
    echo ========================================================================
    pause
    exit /b 1
)

set "SRCDIR=%~dp0"
if "%SRCDIR:~-1%"=="\" set "SRCDIR=%SRCDIR:~0,-1%"
if not exist "%SRCDIR%\SRTOS\KERNEL.ELF" (
    if exist "%SRCDIR%\..\SRTOS\KERNEL.ELF" set "SRCDIR=%SRCDIR%\.."
)
if not exist "%SRCDIR%\SRTOS\KERNEL.ELF" (
    echo [ERROR] Could not find SRTOS\KERNEL.ELF next to this script!
    echo Please extract SurfaceRT_OS-USB-FILES.zip completely before running.
    pause
    exit /b 1
)

:MENU
cls
call :FIND_STATE
echo ========================================================================
echo   SurfaceRT_OS v4.2.3 Smart Dual-Boot Maker (100%% Windows RT 8.1 Safe)
echo ========================================================================
echo   Source Folder : %SRCDIR%
echo   Secure Boot   : !SB_TEXT!
echo   SRTOS Drive   : !SRTOS_DRV!
echo   UEFI Entry    : !SRTOS_GUID!
echo.
echo   Current Drives:
wmic logicaldisk get caption,volumename,filesystem,size,freespace 2>nul | findstr /r /v "^$"
echo.
echo   [1] Install Safe 4 GB FAT32 Dual-Boot + 1-Click Desktop Launcher (Recommended)
echo   [2] Fast Update SurfaceRT_OS Files on Existing SRTOS Partition
echo   [3] Reboot into SurfaceRT_OS RIGHT NOW (One-Shot - next reboot = Windows)
echo   [4] Boot Order ^& UEFI Firmware Entries (Windows Default vs SurfaceRT_OS)
echo   [5] Prepare / Repair Bootable USB Stick (+ Optional UEFI One-Shot Boot)
echo   [6] Uninstall SurfaceRT_OS UEFI Entry ^& Desktop Launcher
echo   [0] Exit
echo.
set "CHOICE="
set /p "CHOICE=Choose an option [0-6]: "

if "%CHOICE%"=="1" goto DO_INSTALL
if "%CHOICE%"=="2" goto DO_UPDATE
if "%CHOICE%"=="3" goto DO_BOOT_ONCE
if "%CHOICE%"=="4" goto DO_ORDER
if "%CHOICE%"=="5" (
    if exist "%~dp0make-bcd-fastboot.cmd" (
        call "%~dp0make-bcd-fastboot.cmd"
    ) else (
        echo [ERROR] make-bcd-fastboot.cmd not found.
        pause
    )
    goto MENU
)
if "%CHOICE%"=="6" goto DO_UNINSTALL
if "%CHOICE%"=="0" exit /b 0
goto MENU

:FIND_STATE
set "SB_TEXT=Unknown"
for /f "tokens=3" %%A in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State" /v UEFISecureBootEnabled 2^>nul ^| findstr /i "UEFISecureBootEnabled"') do (
    if "%%A"=="0x0" set "SB_TEXT=OFF (Unlocked - Ready!)"
    if "%%A"=="0x1" set "SB_TEXT=ON (Run Yahallo to unlock Secure Boot first!)"
)

set "SRTOS_DRV=Not created yet"
set "SRTOS_LETTER="
for %%D in (R S T U V W Y Z D E F G H) do (
    if "!SRTOS_LETTER!"=="" if exist "%%D:\SRTOS\BCD_GUID.TXT" (
        set "SRTOS_LETTER=%%D"
        set "SRTOS_DRV=%%D:\ (FAT32 Ready)"
    )
)
if "!SRTOS_LETTER!"=="" (
    for /f "tokens=1,2" %%A in ('wmic logicaldisk where "DriveType=3" get Caption^,VolumeName 2^>nul') do (
        if /i "%%B"=="SRTOS" (
            set "SRTOS_DRV=%%A\ (FAT32 Ready)"
            set "TMPD=%%A"
            set "SRTOS_LETTER=!TMPD:~0,1!"
        )
    )
)

set "SRTOS_GUID=Not registered yet"
set "GUID_RAW="
if not "!SRTOS_LETTER!"=="" if exist "!SRTOS_LETTER!:\SRTOS\BCD_GUID.TXT" (
    set /p GUID_RAW=<"!SRTOS_LETTER!:\SRTOS\BCD_GUID.TXT"
    if not "!GUID_RAW!"=="" (
        bcdedit /enum !GUID_RAW! >nul 2>&1
        if !errorlevel! equ 0 (
            set "SRTOS_GUID=!GUID_RAW!"
        ) else (
            set "GUID_RAW="
        )
    )
)
if "!GUID_RAW!"=="" (
    set "CUR_ID="
    for /f "tokens=1,2*" %%A in ('bcdedit /enum firmware 2^>nul') do (
        if /i "%%A"=="identifier" set "CUR_ID=%%B"
        if /i "%%A"=="description" if /i "%%B"=="SurfaceRT_OS" if "%%C"=="" (
            set "GUID_RAW=!CUR_ID!"
            set "SRTOS_GUID=!CUR_ID!"
        )
    )
)
exit /b 0

:DO_INSTALL
echo.
if not "!SRTOS_LETTER!"=="" (
    echo Reusing existing SRTOS FAT32 partition on !SRTOS_LETTER!:\ ...
    set "TARGET_DRV=!SRTOS_LETTER!"
    goto COPY_AND_BCD
)

:: Pick a free drive letter (prefer R:)
set "TARGET_DRV="
for %%L in (R S T U V W Y Z) do (
    if "!TARGET_DRV!"=="" if not exist "%%L:\" set "TARGET_DRV=%%L"
)
if "!TARGET_DRV!"=="" set "TARGET_DRV=R"

set "PART_MB=4096"
echo Creating a FAT32 partition (!TARGET_DRV!:\, label SRTOS) at the end of internal eMMC.
echo (Windows C: will be shrunk safely; bootmgfw.efi is NEVER touched!)
set /p "PART_MB=Partition size in MB [Enter = 4096 MB (4 GB), or type e.g. 2048 / 1024]: "
if "%PART_MB%"=="" set "PART_MB=4096"

echo.
echo Running diskpart: shrink C: by %PART_MB% MB -^> create FAT32 !TARGET_DRV!:\ ...
set "DPFILE=%TEMP%\srtos_dp.txt"
(
    echo select volume C
    echo shrink desired=%PART_MB% minimum=512
    echo create partition primary
    echo format fs=fat32 quick label="SRTOS"
    echo assign letter=!TARGET_DRV!
    echo exit
) > "%DPFILE%"

diskpart /s "%DPFILE%"
set "DPERR=!errorlevel!"
del /f /q "%DPFILE%" >nul 2>&1

if !DPERR! neq 0 (
    echo.
    echo [ERROR] diskpart failed (code !DPERR!). Try a smaller size like 2048 or 1024 MB.
    pause
    goto MENU
)
if not exist "!TARGET_DRV!:\" (
    echo [ERROR] Drive !TARGET_DRV!:\ did not mount after diskpart!
    pause
    goto MENU
)
echo [OK] Created !TARGET_DRV!:\ (%PART_MB% MB FAT32, label SRTOS)!

:COPY_AND_BCD
echo.
echo Copying SurfaceRT_OS, ROMS, and Wi-Fi firmware to !TARGET_DRV!:\ ...
call :COPY_FILES "!TARGET_DRV!"

echo Registering clean UEFI Firmware entry via bcdedit /copy {bootmgr}...
echo (100%% Windows RT 8.1 compatible; Windows remains #1 default!)
if not "!GUID_RAW!"=="" (
    if /i not "!GUID_RAW!"=="{bootmgr}" if /i not "!GUID_RAW!"=="{fwbootmgr}" if /i not "!GUID_RAW!"=="{current}" (
        bcdedit /set {fwbootmgr} displayorder !GUID_RAW! /remove >nul 2>&1
        bcdedit /delete !GUID_RAW! /f >nul 2>&1
    )
)

set "NEW_GUID="
for /f "tokens=*" %%L in ('bcdedit /copy {bootmgr} /d "SurfaceRT_OS" 2^>^&1') do (
    echo   %%L
    for /f "tokens=2 delims={}" %%G in ("%%L") do (
        echo {%%G}| findstr /r "^{[0-9a-fA-F][0-9a-fA-F]*-[0-9a-fA-F-]*}$" >nul && set "NEW_GUID={%%G}"
    )
)

if "!NEW_GUID!"=="" (
    echo [ERROR] bcdedit /copy {bootmgr} failed! Make sure you ran as Administrator.
    pause
    goto MENU
)

echo Configuring UEFI entry !NEW_GUID! -^> !TARGET_DRV!:\EFI\SRTOS\BOOTARM.EFI ...
bcdedit /set !NEW_GUID! device partition=!TARGET_DRV!:
if !errorlevel! neq 0 (
    echo [ERROR] Failed to set device partition=!TARGET_DRV!:
    pause
    goto MENU
)
bcdedit /set !NEW_GUID! path \EFI\SRTOS\BOOTARM.EFI
if !errorlevel! neq 0 (
    echo [ERROR] Failed to set path \EFI\SRTOS\BOOTARM.EFI
    pause
    goto MENU
)
bcdedit /set {fwbootmgr} displayorder !NEW_GUID! /addlast
bcdedit /set {fwbootmgr} displayorder {bootmgr} /addfirst

echo !NEW_GUID!>"!TARGET_DRV!:\SRTOS\BCD_GUID.TXT"
call :MAKE_DESKTOP_LAUNCHER "!TARGET_DRV!" "!NEW_GUID!"

echo.
echo ========================================================================
echo   SUCCESS! Safe UEFI Dual-Boot Installed on !TARGET_DRV!:\ (Windows 100%% Safe!)
echo ========================================================================
echo   * Windows RT 8.1 stays #1 DEFAULT (bootmgfw.efi was NOT modified!)
echo   * UEFI Firmware Entry    : !NEW_GUID! -^> !TARGET_DRV!:\EFI\SRTOS\BOOTARM.EFI
echo   * Drop NES/GB games into : !TARGET_DRV!:\ROMS\
echo   * 1-Click Fast Boot      : Desktop -^> "Boot SurfaceRT_OS Now.cmd"
echo     (Boots from internal eMMC in ~3s; next reboot returns to Windows RT!)
echo.
set "NOWBOOT="
set /p "NOWBOOT=Reboot into SurfaceRT_OS right now? [Y/N]: "
if /i "%NOWBOOT%"=="Y" (
    set "GUID_RAW=!NEW_GUID!"
    goto DO_BOOT_ONCE
)
goto MENU

:DO_UPDATE
if "!SRTOS_LETTER!"=="" (
    echo [ERROR] No SRTOS partition found yet! Run option [1] first.
    pause
    goto MENU
)
echo.
echo Updating SurfaceRT_OS files on !SRTOS_LETTER!:\ ...
call :COPY_FILES "!SRTOS_LETTER!"
if not "!GUID_RAW!"=="" call :MAKE_DESKTOP_LAUNCHER "!SRTOS_LETTER!" "!GUID_RAW!"
echo [OK] Updated !SRTOS_LETTER!:\ successfully!
pause
goto MENU

:DO_BOOT_ONCE
if "!GUID_RAW!"=="" (
    echo [ERROR] SurfaceRT_OS UEFI entry not found! Run option [1] first.
    pause
    goto MENU
)
echo.
echo Setting UEFI BootNext (one-shot) to SurfaceRT_OS (!GUID_RAW!)...
bcdedit /set {fwbootmgr} bootsequence !GUID_RAW!
if !errorlevel! neq 0 (
    echo [ERROR] bcdedit /set {fwbootmgr} bootsequence failed!
    pause
    goto MENU
)
echo Rebooting into SurfaceRT_OS in 3 seconds (next reboot returns to Windows RT)...
shutdown /r /t 3
pause
exit /b 0

:DO_ORDER
echo.
echo   [1] Keep Windows RT 8.1 #1 Default (Recommended - use 1-Click to boot SurfaceRT_OS)
echo   [2] Show current UEFI Firmware Boot Entries (bcdedit /enum firmware)
echo   [0] Back
echo.
set "ORD="
set /p "ORD=Choose [0-2]: "
if "%ORD%"=="1" (
    bcdedit /set {fwbootmgr} displayorder {bootmgr} /addfirst
    echo [OK] Windows RT 8.1 ({bootmgr}) is #1 default.
    pause
)
if "%ORD%"=="2" (
    bcdedit /enum firmware
    pause
)
goto MENU

:DO_UNINSTALL
echo.
if not "!GUID_RAW!"=="" (
    if /i not "!GUID_RAW!"=="{bootmgr}" if /i not "!GUID_RAW!"=="{fwbootmgr}" if /i not "!GUID_RAW!"=="{current}" (
        bcdedit /set {fwbootmgr} displayorder !GUID_RAW! /remove >nul 2>&1
        bcdedit /delete !GUID_RAW! /f
        echo [OK] Removed UEFI firmware entry !GUID_RAW!.
    )
) else (
    echo No SurfaceRT_OS UEFI entry found.
)
bcdedit /set {fwbootmgr} displayorder {bootmgr} /addfirst >nul 2>&1
del /f /q "%USERPROFILE%\Desktop\Boot SurfaceRT_OS Now.cmd" >nul 2>&1
del /f /q "%USERPROFILE%\Desktop\Boot SurfaceRT_OS Now.lnk" >nul 2>&1
echo [OK] Windows RT 8.1 boot is clean. (Delete the SRTOS partition in Disk Management anytime to reclaim space.)
pause
goto MENU

:COPY_FILES
set "DST=%~1:"
if not exist "%DST%\EFI\SRTOS" mkdir "%DST%\EFI\SRTOS"
if not exist "%DST%\EFI\BOOT" mkdir "%DST%\EFI\BOOT"
if exist "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" (
    copy /y "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" "%DST%\EFI\SRTOS\BOOTARM.EFI" >nul
    copy /y "%SRCDIR%\EFI\SRTOS\BOOTARM.EFI" "%DST%\EFI\BOOT\BOOTARM.EFI" >nul
) else (
    copy /y "%SRCDIR%\EFI\BOOT\BOOTARM.EFI" "%DST%\EFI\SRTOS\BOOTARM.EFI" >nul
    copy /y "%SRCDIR%\EFI\BOOT\BOOTARM.EFI" "%DST%\EFI\BOOT\BOOTARM.EFI" >nul
)
if exist "%SRCDIR%\SRTOS" xcopy /e /i /y /q "%SRCDIR%\SRTOS" "%DST%\SRTOS" >nul
if exist "%SRCDIR%\ROMS" xcopy /e /i /y /q "%SRCDIR%\ROMS" "%DST%\ROMS" >nul
if exist "%SRCDIR%\FIRMWARE" xcopy /e /i /y /q "%SRCDIR%\FIRMWARE" "%DST%\FIRMWARE" >nul
if exist "%SRCDIR%\SERVICES" xcopy /e /i /y /q "%SRCDIR%\SERVICES" "%DST%\SERVICES" >nul
exit /b 0

:MAKE_DESKTOP_LAUNCHER
set "LD=%~1"
set "LG=%~2"
set "DESK_CMD=%USERPROFILE%\Desktop\Boot SurfaceRT_OS Now.cmd"
(
    echo @echo off
    echo :: 1-Click Fast Boot into SurfaceRT_OS ^(~3s from internal eMMC^). Next reboot returns to Windows RT!
    echo bcdedit /enum {current} ^>nul 2^>^&1
    echo if %%errorlevel%% neq 0 ^(
    echo     echo [!] Right-click "Boot SurfaceRT_OS Now.cmd" -^> Run as administrator
    echo     pause
    echo     exit /b 1
    echo ^)
    echo echo Setting UEFI BootNext ^(one-shot^) to SurfaceRT_OS ^(%LG%^)...
    echo bcdedit /set {fwbootmgr} bootsequence %LG%
    echo if %%errorlevel%% neq 0 ^(
    echo     echo [ERROR] bcdedit /set {fwbootmgr} bootsequence failed!
    echo     pause
    echo     exit /b 1
    echo ^)
    echo echo Rebooting into SurfaceRT_OS now ^(next reboot returns to Windows RT^)...
    echo shutdown /r /t 0
) > "%DESK_CMD%"
copy /y "%DESK_CMD%" "%LD%:\SRTOS\Boot-SurfaceRT_OS-Once.cmd" >nul
exit /b 0
