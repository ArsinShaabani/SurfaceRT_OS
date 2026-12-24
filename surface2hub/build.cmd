@echo off
setlocal
set "CSC=C:\Windows\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
    echo [ERROR] .NET 4.x csc.exe not found at %CSC%
    exit /b 1
)

set "DIR=%~dp0"
set "OUT=%DIR%bin"
if not exist "%OUT%" mkdir "%OUT%"

echo Compiling Surface2Hub.exe v3.0 (.NET 4.5 AnyCPU -> iOS 27 Liquid Glass + RomM Game Vault)...
"%CSC%" /nologo /optimize+ /platform:anycpu /target:winexe ^
    /out:"%OUT%\Surface2Hub.exe" ^
    /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
    /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll ^
    "%DIR%Core.cs" ^
    "%DIR%LiquidGlass.cs" ^
    "%DIR%SystemModules.cs" ^
    "%DIR%RetroCores.cs" ^
    "%DIR%SmsCore.cs" ^
    "%DIR%GenesisCore.cs" ^
    "%DIR%RomMVault.cs" ^
    "%DIR%RetroConsoleModule.cs" ^
    "%DIR%RemoteAndDeckModules.cs" ^
    "%DIR%CreativeAndDeskModules.cs" ^
    "%DIR%SettingsAndHomeModules.cs" ^
    "%DIR%Program.cs"
if %errorlevel% neq 0 exit /b %errorlevel%

echo Compiling Surface2Hub_PCAgent.exe (Windows PC Companion for 2nd Monitor + Stream Deck + HUD)...
"%CSC%" /nologo /optimize+ /platform:anycpu /target:winexe ^
    /out:"%OUT%\Surface2Hub_PCAgent.exe" ^
    /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
    "%DIR%Surface2Hub_PCAgent.cs"
if %errorlevel% neq 0 exit /b %errorlevel%

copy /y "%DIR%Enable-Surface2Hub-On-WinRT.cmd" "%OUT%\Enable-Surface2Hub-On-WinRT.cmd" >nul
echo [OK] Built %OUT%\Surface2Hub.exe and %OUT%\Surface2Hub_PCAgent.exe!
exit /b 0
