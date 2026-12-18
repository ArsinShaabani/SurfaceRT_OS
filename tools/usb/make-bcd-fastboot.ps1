<#
.SYNOPSIS
    Interactive 3-Second BCD FastBoot USB Wrapper for Surface 2 / Surface RT.
.DESCRIPTION
    Never closes unexpectedly on error! Lists removable FAT32 USB drives, lets
    you pick the drive letter interactively (or pass -UsbDrive E:), auto-finds
    Microsoft's Surface 2 bootarm.efi (on Windows RT or BMR backup), and builds
    a 0-second-timeout BCD store pointing straight to \EFI\SRTOS\BOOTARM.EFI.
#>

[CmdletBinding()]
param(
    [string]$UsbDrive = "",
    [string]$MsBootarm = ""
)

$ErrorActionPreference = "Stop"

try {
    $principal = New-Object Security.Principal.WindowsPrincipal(
        [Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "Please run as Administrator (right-click make-bcd-fastboot.cmd -> Run as Administrator)."
    }

    Write-Host "==========================================================" -ForegroundColor Cyan
    Write-Host "  SurfaceRT_OS - 3-Second BCD FastBoot USB Setup" -ForegroundColor White
    Write-Host "==========================================================" -ForegroundColor Cyan

    if (-not $UsbDrive) {
        Write-Host ""
        Write-Host "Detected removable / FAT32 drives:" -ForegroundColor Yellow
        $drives = Get-WmiObject Win32_LogicalDisk | Where-Object { $_.DriveType -eq 2 -or $_.FileSystem -eq "FAT32" }
        foreach ($d in $drives) {
            $gb = if ($d.Size) { [math]::Round($d.Size / 1GB, 2) } else { 0 }
            $hasK = if (Test-Path "$($d.DeviceID)\SRTOS\KERNEL.ELF") { "[SRTOS FOUND]" } else { "" }
            Write-Host ("  {0,-4} {1,-12} {2,-8} {3,6} GB  {4}" -f $d.DeviceID, $d.VolumeName, $d.FileSystem, $gb, $hasK)
        }
        Write-Host ""
        $UsbDrive = Read-Host "Enter your FAT32 USB drive letter (e.g. E or E:)"
    }

    $root = $UsbDrive.Trim().TrimEnd('\', '/')
    if ($root.Length -eq 1) { $root = "${root}:" }
    $root = "${root}\"

    if (-not (Test-Path $root)) {
        throw "USB drive not found: $root"
    }
    if (-not (Test-Path (Join-Path $root "SRTOS\KERNEL.ELF"))) {
        throw "Missing ${root}SRTOS\KERNEL.ELF ! Extract SurfaceRT_OS-USB-FILES.zip to $root first."
    }

    if (-not $MsBootarm) {
        $candidates = @(
            "$env:SystemRoot\Boot\EFI\bootmgfw.efi",
            (Join-Path $PSScriptRoot "..\..\..\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"),
            "$env:USERPROFILE\.gemini\antigravity\scratch\Surface2_BMR_Backup\EFI\Boot\bootarm.efi",
            "C:\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"
        )
        foreach ($c in $candidates) {
            if ($c -and (Test-Path $c)) {
                # Verify it is an ARM32 (0x01C2) PE before accepting!
                $bytes = [System.IO.File]::ReadAllBytes($c)
                if ($bytes.Length -gt 0x100) {
                    $e = [BitConverter]::ToUInt32($bytes, 0x3C)
                    if ($e + 6 -lt $bytes.Length) {
                        $mach = [BitConverter]::ToUInt16($bytes, $e + 4)
                        if ($mach -eq 0x01C2) {
                            $MsBootarm = (Resolve-Path $c).Path
                            break
                        }
                    }
                }
            }
        }
    }

    if (-not $MsBootarm -or -not (Test-Path $MsBootarm)) {
        Write-Host ""
        Write-Host "Could not auto-locate Surface 2 ARM32 bootarm.efi (0x01C2)." -ForegroundColor Yellow
        $MsBootarm = (Read-Host "Paste full path to Surface 2 BMR EFI\Boot\bootarm.efi").Trim('"')
        if (-not $MsBootarm -or -not (Test-Path $MsBootarm)) {
            throw "File not found: $MsBootarm"
        }
    }

    Write-Host "Using Microsoft ARM32 Stage 0: $MsBootarm" -ForegroundColor Cyan

    # Ensure SurfaceRT_OS loader is at \EFI\SRTOS\BOOTARM.EFI
    $srtosDir = Join-Path $root "EFI\SRTOS"
    $srtosLoader = Join-Path $srtosDir "BOOTARM.EFI"
    if (-not (Test-Path $srtosLoader)) {
        $curLoader = Join-Path $root "EFI\BOOT\BOOTARM.EFI"
        if (-not (Test-Path $curLoader)) {
            throw "Could not find SurfaceRT_OS BOOTARM.EFI on $root"
        }
        New-Item -ItemType Directory -Force -Path $srtosDir | Out-Null
        Copy-Item -Force $curLoader $srtosLoader
    }

    New-Item -ItemType Directory -Force -Path (Join-Path $root "EFI\Boot") | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $root "EFI\Microsoft\Boot") | Out-Null
    Copy-Item -Force $MsBootarm (Join-Path $root "EFI\Boot\bootarm.efi")
    Copy-Item -Force $MsBootarm (Join-Path $root "bootmgr.efi")
    Copy-Item -Force $MsBootarm (Join-Path $root "EFI\Microsoft\Boot\bootmgfw.efi")

    $bcd = Join-Path $root "EFI\Microsoft\Boot\BCD"
    if (Test-Path $bcd) { Remove-Item -Force $bcd }

    & bcdedit /createstore $bcd | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "bcdedit /createstore failed!" }

    & bcdedit /store $bcd /create "{bootmgr}" /d "SurfaceRT_OS FastBoot" | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" device boot | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" timeout 0 | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" nointegritychecks yes | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" testsigning yes | Out-Null

    $createOut = & bcdedit /store $bcd /create /d "SurfaceRT_OS" /application bootapp 2>&1
    if ($LASTEXITCODE -ne 0 -or -not (($createOut -join " ") -match "(\{[0-9a-fA-F-]+\})")) {
        throw "bcdedit /create bootapp failed: $($createOut -join ' ')"
    }
    $guid = $Matches[1]

    & bcdedit /store $bcd /set $guid device boot | Out-Null
    & bcdedit /store $bcd /set $guid path "\EFI\SRTOS\BOOTARM.EFI" | Out-Null
    & bcdedit /store $bcd /set $guid nointegritychecks yes | Out-Null
    & bcdedit /store $bcd /set $guid testsigning yes | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" default $guid | Out-Null
    & bcdedit /store $bcd /set "{bootmgr}" displayorder $guid | Out-Null

    Write-Host ""
    Write-Host "SUCCESS! 3-Second BCD FastBoot USB ready on $root" -ForegroundColor Green
    Write-Host "  Stage 0: \EFI\Boot\bootarm.efi (Microsoft ARM32, 0s timeout)" -ForegroundColor Cyan
    Write-Host "  Stage 1: \EFI\SRTOS\BOOTARM.EFI (SurfaceRT_OS loader)" -ForegroundColor Cyan
    Write-Host "  Stage 2: \SRTOS\KERNEL.ELF" -ForegroundColor Cyan
    Write-Host ""
    & bcdedit /store $bcd /enum all
} catch {
    Write-Host ""
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
} finally {
    Write-Host ""
    Read-Host "Press Enter to close" | Out-Null
}
