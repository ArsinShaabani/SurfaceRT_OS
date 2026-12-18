<#
.SYNOPSIS
    Wraps SurfaceRT_OS on a FAT32 USB stick behind your own Microsoft signed
    Surface 2 bootarm.efi + a 0-second BCD store (same 3-second boot path as
    BMR Recovery and Tegra Jailbreak USB).

.DESCRIPTION
    If Surface 2 UEFI takes several minutes before launching an unsigned
    \EFI\BOOT\BOOTARM.EFI directly, this script copies your own local
    Microsoft Surface 2 bootarm.efi (from a Surface 2 BMR recovery backup)
    into <UsbDrive>\EFI\Boot\bootarm.efi + <UsbDrive>\bootmgr.efi, places
    SurfaceRT_OS's loader at <UsbDrive>\EFI\SRTOS\BOOTARM.EFI, and generates
    a clean <UsbDrive>\EFI\Microsoft\Boot\BCD with timeout=0 pointing straight
    to \EFI\SRTOS\BOOTARM.EFI.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File make-bcd-fastboot.ps1 -UsbDrive E: -MsBootarm C:\...\Surface2_BMR_Backup\EFI\Boot\bootarm.efi
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$UsbDrive,

    [string]$MsBootarm = ""
)

$ErrorActionPreference = "Stop"

# Normalize drive root (e.g. "E" or "E:" -> "E:\")
$root = $UsbDrive.TrimEnd('\', '/')
if ($root.Length -eq 1) { $root = "${root}:" }
$root = "${root}\"

if (-not (Test-Path $root)) {
    throw "USB drive not found: $root"
}
if (-not (Test-Path (Join-Path $root "SRTOS\KERNEL.ELF"))) {
    throw "Extract SurfaceRT_OS-USB-FILES.zip to $root first (missing SRTOS\KERNEL.ELF)."
}

# Locate user's own local Microsoft Surface 2 bootarm.efi if not provided
if (-not $MsBootarm) {
    $candidates = @(
        (Join-Path $PSScriptRoot "..\..\..\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"),
        "$env:USERPROFILE\.gemini\antigravity\scratch\Surface2_BMR_Backup\EFI\Boot\bootarm.efi",
        "C:\Surface2_BMR_Backup\EFI\Boot\bootarm.efi"
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) {
            $MsBootarm = (Resolve-Path $c).Path
            break
        }
    }
}

if (-not $MsBootarm -or -not (Test-Path $MsBootarm)) {
    throw "Please specify -MsBootarm <path to your Surface 2 BMR EFI\Boot\bootarm.efi>"
}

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

# Install Microsoft signed bootarm.efi as Stage 0
New-Item -ItemType Directory -Force -Path (Join-Path $root "EFI\Boot") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $root "EFI\Microsoft\Boot") | Out-Null
Copy-Item -Force $MsBootarm (Join-Path $root "EFI\Boot\bootarm.efi")
Copy-Item -Force $MsBootarm (Join-Path $root "bootmgr.efi")
Copy-Item -Force $MsBootarm (Join-Path $root "EFI\Microsoft\Boot\bootmgfw.efi")

# Build fresh 0-second BCD pointing to \EFI\SRTOS\BOOTARM.EFI
$bcd = Join-Path $root "EFI\Microsoft\Boot\BCD"
if (Test-Path $bcd) { Remove-Item -Force $bcd }

& bcdedit /createstore $bcd | Out-Null
if ($LASTEXITCODE -ne 0) { throw "bcdedit /createstore failed (run PowerShell as Administrator!)" }

& bcdedit /store $bcd /create "{bootmgr}" /d "SurfaceRT_OS FastBoot" | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" device boot | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" timeout 0 | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" nointegritychecks yes | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" testsigning yes | Out-Null

$createOut = & bcdedit /store $bcd /create /d "SurfaceRT_OS" /application bootapp
if ($LASTEXITCODE -ne 0) { throw "bcdedit /create bootapp failed: $createOut" }
if ($createOut -match "(\{[0-9a-fA-F-]+\})") {
    $guid = $Matches[1]
} else {
    throw "Could not parse GUID from bcdedit output: $createOut"
}

& bcdedit /store $bcd /set $guid device boot | Out-Null
& bcdedit /store $bcd /set $guid path "\EFI\SRTOS\BOOTARM.EFI" | Out-Null
& bcdedit /store $bcd /set $guid nointegritychecks yes | Out-Null
& bcdedit /store $bcd /set $guid testsigning yes | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" default $guid | Out-Null
& bcdedit /store $bcd /set "{bootmgr}" displayorder $guid | Out-Null

Write-Host ""
Write-Host "SUCCESS! Fast BCD chainload USB ready on $root" -ForegroundColor Green
Write-Host "  Stage 0: \EFI\Boot\bootarm.efi (Microsoft signed, 0s timeout)" -ForegroundColor Cyan
Write-Host "  Stage 1: \EFI\SRTOS\BOOTARM.EFI (SurfaceRT_OS PE32 loader)" -ForegroundColor Cyan
Write-Host "  Stage 2: \SRTOS\KERNEL.ELF" -ForegroundColor Cyan
Write-Host ""
& bcdedit /store $bcd /enum all
