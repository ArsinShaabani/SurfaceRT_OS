@echo off
setlocal EnableDelayedExpansion
title Surface2Hub - Windows RT 8.1 One-Time Setup (Enable Test Mode + UMCI Audit Mode)
color 0A

bcdedit /enum {current} >nul 2>&1
if !errorlevel! neq 0 (
    echo ========================================================================
    echo   [!] Administrator privileges required!
    echo   Right-click Enable-Surface2Hub-On-WinRT.cmd -^> "Run as administrator"
    echo ========================================================================
    pause
    exit /b 1
)

echo ========================================================================
echo   Surface2Hub - Windows RT 8.1 App Enabler (Test Mode + UMCI Audit)
echo ========================================================================
echo   This enables Windows RT 8.1 to run Surface2Hub.exe directly on Desktop.
echo   (Requires Yahallo / Golden Keys unlock, which you already applied!)
echo.

echo [1/4] Enabling BCD Test Signing ^& NoIntegrityChecks...
bcdedit /set {bootmgr} testsigning on
bcdedit /set {current} testsigning on
bcdedit /set {current} nointegritychecks yes

echo [2/4] Enabling UMCI Audit Mode in Registry...
reg add "HKLM\SYSTEM\CurrentControlSet\Control\CI" /v "UMCIAuditMode" /t REG_DWORD /d 1 /f

echo [3/4] Allowing Surface2Hub Wi-Fi Drop ^(port 8080^) in Windows Firewall...
netsh advfirewall firewall delete rule name="Surface2Hub WiFi Drop" >nul 2>&1
netsh advfirewall firewall add rule name="Surface2Hub WiFi Drop" dir=in action=allow protocol=TCP localport=8080 >nul 2>&1

echo [4/4] Creating Desktop shortcut to Surface2Hub.exe...
if exist "%~dp0Surface2Hub.exe" (
    echo @echo off > "%USERPROFILE%\Desktop\Launch Surface2Hub.cmd"
    echo start "" "%~dp0Surface2Hub.exe" >> "%USERPROFILE%\Desktop\Launch Surface2Hub.cmd"
    echo.
    set "AUTOSTART="
    set /p "AUTOSTART=Launch Surface2Hub automatically on Windows Startup? [Y/N]: "
    if /i "!AUTOSTART!"=="Y" (
        reg add "HKCU\Software\Microsoft\Windows\CurrentVersion\Run" /v "Surface2Hub" /t REG_SZ /d "\"%~dp0Surface2Hub.exe\"" /f >nul
        echo [OK] Added Surface2Hub to Windows Startup ^(toggle anytime in Settings^)!
    ) else (
        reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\Run" /v "Surface2Hub" /f >nul 2>&1
    )
)

echo.
echo ========================================================================
echo   DONE! Reboot ONCE now, then double-click Surface2Hub.exe!
echo ========================================================================
set "RB="
set /p "RB=Reboot Surface 2 right now? [Y/N]: "
if /i "%RB%"=="Y" shutdown /r /t 3
pause
exit /b 0
