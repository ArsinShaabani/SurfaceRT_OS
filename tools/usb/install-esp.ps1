<#
.SYNOPSIS
    Installs SurfaceRT_OS into the Surface 2 / Surface RT internal eMMC EFI
    System Partition (ESP) for instant ~3-second booting and clean Dual-Boot.

.DESCRIPTION
    Works on Windows RT 8.1 ARM (PowerShell 3.0 / 4.0) without relying on
    Get-Partition, using built-in mountvol /S and bcdedit.

    Modes:
      (no mode flags)  Interactive 4-choice menu
      -ReplaceBootmgr  Full Dual-Boot via \EFI\Microsoft\Boot\bootmgfw.efi
                       (preserves original as bootmgfw-windows.efi; Vol-Down
                       or '3' in boot menu returns to Windows RT)
      -BcdOnly         Adds an extra firmware bcdedit entry only
      -UpdateOnly      Fast update of BOOTARM.EFI, SRTOS\*, SERVICES\*, FIRMWARE\*
      -Restore         Removes SurfaceRT_OS and restores Windows bootmgfw.efi
#>

[CmdletBinding()]
param(
    [string]$Source = "",
    [switch]$ReplaceBootmgr,
    [switch]$BcdOnly,
    [switch]$UpdateOnly,
    [switch]$Restore,
    [switch]$NoPause
)

$ErrorActionPreference = "Stop"
$entryName = "SurfaceRT_OS"
$exitCode = 0
$mountedByScript = $false
$mountedDrive = $null

function Get-EspDriveLetter {
    # Check if an ESP is already mounted on a drive letter (look for EFI\Microsoft\Boot\bootmgfw.efi)
    foreach ($c in @("S", "Y", "Z", "X", "W", "V", "U", "T")) {
        $p = "${c}:\EFI\Microsoft\Boot\bootmgfw.efi"
        if (Test-Path $p) {
            return @{ Letter = $c; MountedHere = $false }
        }
    }
    # Pick the first unused drive letter and mount the system ESP via mountvol /S
    foreach ($c in @("S", "T", "U", "V", "W", "X", "Y", "Z")) {
        if (-not (Test-Path "${c}:\")) {
            Write-Host "Mounting internal EFI System Partition on ${c}: ..."
            $out = & mountvol "${c}:" /S 2>&1
            if ($LASTEXITCODE -eq 0 -and (Test-Path "${c}:\EFI")) {
                return @{ Letter = $c; MountedHere = $true }
            }
            Write-Host ("  mountvol ${c}: /S returned ${LASTEXITCODE}: $out") -ForegroundColor DarkGray
        }
    }
    throw "Could not mount the internal EFI System Partition with mountvol /S."
}

function Copy-Verified {
    param([string]$Src, [string]$Dst)
    $parent = Split-Path -Parent $Dst
    if (-not (Test-Path $parent)) {
        New-Item -ItemType Directory -Force -Path $parent | Out-Null
    }
    Copy-Item -Force $Src $Dst
    $sLen = (Get-Item $Src).Length
    $dLen = (Get-Item $Dst).Length
    if ($sLen -ne $dLen) {
        throw "Size mismatch copying $Src ($sLen B) to $Dst ($dLen B)"
    }
}

function Remove-BootEntry {
    $enum = & bcdedit /enum firmware 2>$null
    if (-not $enum) { return }
    $id = $null
    for ($i = 0; $i -lt $enum.Count; $i++) {
        if ($enum[$i] -match "^description\s+$entryName") {
            for ($j = $i; $j -ge 0; $j--) {
                if ($enum[$j] -match "^identifier\s+(\{[0-9a-fA-F-]+\})") {
                    $id = $Matches[1]
                    break
                }
            }
        }
    }
    if ($id) {
        & bcdedit /delete $id /f | Out-Null
        Write-Host "Removed firmware boot entry $id"
    }
}

try {
    $principal = New-Object Security.Principal.WindowsPrincipal(
        [Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "This script needs Administrator privileges. Right-click install-dualboot.cmd -> Run as Administrator."
    }

    $scriptDir = $PSScriptRoot
    if (-not $scriptDir) {
        $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    }
    if (-not $Source) {
        if (Test-Path (Join-Path $scriptDir "EFI\BOOT\BOOTARM.EFI")) {
            $Source = $scriptDir
        } elseif ($scriptDir.Length -ge 3 -and (Test-Path (Join-Path $scriptDir.Substring(0, 3) "EFI\BOOT\BOOTARM.EFI"))) {
            $Source = $scriptDir.Substring(0, 3)
        }
    }

    $sb = "unknown"
    try {
        $sb = (Get-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State" `
                 -Name UEFISecureBootEnabled -ErrorAction Stop).UEFISecureBootEnabled
    } catch { }
    if ("$sb" -eq "1" -and -not $Restore) {
        throw "Secure Boot is ENABLED! Disable Secure Boot first (Tegra Jailbreak USB / Golden Keys) before writing BOOTARM.EFI to eMMC."
    }
    Write-Host "Secure Boot state: $sb (OK to proceed)" -ForegroundColor Cyan

    if (-not $ReplaceBootmgr -and -not $BcdOnly -and -not $UpdateOnly -and -not $Restore) {
        Write-Host ""
        Write-Host "============================================================" -ForegroundColor Cyan
        Write-Host "  SurfaceRT_OS Internal eMMC Dual-Boot Installer (Surface 2)" -ForegroundColor Cyan
        Write-Host "============================================================" -ForegroundColor Cyan
        Write-Host "  [1] Install SurfaceRT_OS Dual-Boot on eMMC (Recommended)"
        Write-Host "      -> 3s boot from eMMC; Vol-Down / [3] boots Windows RT 8.1"
        Write-Host "  [2] Add bcdedit firmware entry only (leave bootmgfw untouched)"
        Write-Host "  [3] Fast Update existing eMMC install (loader/kernel/firmware)"
        Write-Host "  [4] Restore original Windows RT 8.1 boot manager (Undo all)"
        Write-Host ""
        $pick = (Read-Host "Choose 1, 2, 3, or 4 [default=1]").Trim()
        if ($pick -eq "" -or $pick -eq "1") {
            $ReplaceBootmgr = $true
        } elseif ($pick -eq "2") {
            $BcdOnly = $true
        } elseif ($pick -eq "3") {
            $UpdateOnly = $true
        } elseif ($pick -eq "4") {
            $Restore = $true
        } else {
            throw "Invalid menu selection '$pick'."
        }
    }

    $espInfo = Get-EspDriveLetter
    $letter = $espInfo.Letter
    $mountedByScript = $espInfo.MountedHere
    $mountedDrive = "${letter}:"
    $espRoot  = "${letter}:\"
    $srtos    = Join-Path $espRoot "SRTOS"
    $efiDir   = Join-Path $espRoot "EFI\SRTOS"
    $bootDir  = Join-Path $espRoot "EFI\BOOT"
    $bootmgr  = Join-Path $espRoot "EFI\Microsoft\Boot\bootmgfw.efi"
    $winCopy  = Join-Path $espRoot "EFI\Microsoft\Boot\bootmgfw-windows.efi"

    Write-Host "Internal ESP mounted at $espRoot" -ForegroundColor Green

    if ($Restore) {
        Remove-BootEntry
        if (Test-Path $winCopy) {
            $wLen = (Get-Item $winCopy).Length
            if ($wLen -lt 100000) {
                throw "Backup $winCopy looks too small ($wLen bytes); refusing to overwrite bootmgfw.efi."
            }
            Copy-Verified $winCopy $bootmgr
            Remove-Item -Force $winCopy
            Write-Host "Restored original Windows bootmgfw.efi ($wLen bytes)" -ForegroundColor Green
        } else {
            Write-Host "No bootmgfw-windows.efi backup found (bootmgfw.efi already original)."
        }
        if (Test-Path $efiDir) { Remove-Item -Recurse -Force $efiDir }
        if (Test-Path $srtos)  { Remove-Item -Recurse -Force $srtos }
        Write-Host "SurfaceRT_OS cleanly removed from internal eMMC." -ForegroundColor Green
    } else {
        if (-not $Source) {
            throw "Pass -Source pointing to the USB root containing EFI\BOOT\BOOTARM.EFI, e.g. -Source D:\"
        }
        $Source = (Resolve-Path $Source).Path.TrimEnd("\") + "\"
        foreach ($needed in @("EFI\BOOT\BOOTARM.EFI", "SRTOS\KERNEL.ELF", "SRTOS\DEFAULT")) {
            if (-not (Test-Path (Join-Path $Source $needed))) {
                throw "$Source does not contain $needed"
            }
        }
        Write-Host "Source stick: $Source"

        New-Item -ItemType Directory -Force -Path $efiDir  | Out-Null
        New-Item -ItemType Directory -Force -Path $srtos   | Out-Null
        New-Item -ItemType Directory -Force -Path $bootDir | Out-Null

        Copy-Verified (Join-Path $Source "EFI\BOOT\BOOTARM.EFI") (Join-Path $efiDir "BOOTARM.EFI")
        Copy-Verified (Join-Path $Source "EFI\BOOT\BOOTARM.EFI") (Join-Path $bootDir "BOOTARM.EFI")

        $savedDefault = Join-Path $srtos "DEFAULT"
        $keepDefault = ($UpdateOnly -and (Test-Path $savedDefault))
        Get-ChildItem (Join-Path $Source "SRTOS") -File | ForEach-Object {
            if ($keepDefault -and $_.Name.ToUpper() -eq "DEFAULT") {
                return
            }
            Copy-Verified $_.FullName (Join-Path $srtos $_.Name)
        }

        if (Test-Path (Join-Path $Source "SERVICES")) {
            New-Item -ItemType Directory -Force -Path (Join-Path $espRoot "SERVICES") | Out-Null
            Get-ChildItem (Join-Path $Source "SERVICES") -File | ForEach-Object {
                Copy-Verified $_.FullName (Join-Path $espRoot ("SERVICES\" + $_.Name))
            }
        }
        if (Test-Path (Join-Path $Source "FIRMWARE")) {
            New-Item -ItemType Directory -Force -Path (Join-Path $espRoot "FIRMWARE") | Out-Null
            Get-ChildItem (Join-Path $Source "FIRMWARE") -File | ForEach-Object {
                Copy-Verified $_.FullName (Join-Path $espRoot ("FIRMWARE\" + $_.Name))
            }
            Write-Host "Copied Wi-Fi firmware to \FIRMWARE on internal ESP" -ForegroundColor Green
        }
        Write-Host "Copied loader, kernel, config, and modules to $espRoot"

        if ($ReplaceBootmgr) {
            if ((Test-Path $bootmgr) -and (-not (Test-Path $winCopy))) {
                $origLen = (Get-Item $bootmgr).Length
                if ($origLen -lt 100000) {
                    Write-Host "WARNING: $bootmgr is only $origLen bytes (may already be replaced)." -ForegroundColor Yellow
                }
                Copy-Verified $bootmgr $winCopy
                Write-Host "Backed up original Windows bootmgfw.efi -> bootmgfw-windows.efi ($origLen bytes)" -ForegroundColor Cyan
            }
            if (-not (Test-Path $winCopy)) {
                throw "Safety check failed: $winCopy does not exist, refusing to overwrite $bootmgr."
            }
            Copy-Verified (Join-Path $Source "EFI\BOOT\BOOTARM.EFI") $bootmgr
            Write-Host "Installed SurfaceRT_OS Dual-Boot loader at \EFI\Microsoft\Boot\bootmgfw.efi" -ForegroundColor Green
        } elseif ($BcdOnly) {
            Remove-BootEntry
            $copy = & bcdedit /copy "{bootmgr}" /d $entryName 2>&1
            if ($copy -match "(\{[0-9a-fA-F-]+\})") {
                $guid = $Matches[1]
                & bcdedit /set $guid device "partition=${letter}:" | Out-Null
                & bcdedit /set $guid path "\EFI\SRTOS\BOOTARM.EFI" | Out-Null
                & bcdedit /set "{fwbootmgr}" displayorder $guid /addfirst | Out-Null
                Write-Host "Registered firmware boot entry $guid ($entryName)" -ForegroundColor Green
            } else {
                throw "bcdedit failed: $copy"
            }
        } else {
            Write-Host "Fast update complete (existing boot manager / DEFAULT preserved)." -ForegroundColor Green
        }

        Write-Host ""
        Write-Host "DONE! Reboot without holding any USB stick:" -ForegroundColor Green
        Write-Host "  * Normal power-on   -> boots SurfaceRT_OS in ~3s from internal eMMC!" -ForegroundColor Cyan
        Write-Host "  * Press Vol-Down / 3 during the 3s menu -> boots Windows RT 8.1!" -ForegroundColor Cyan
        Write-Host "  * Undo anytime      -> double-click restore-windows-boot.cmd" -ForegroundColor Cyan
    }
} catch {
    Write-Host ""
    Write-Host "ERROR: $_" -ForegroundColor Red
    $exitCode = 1
} finally {
    if ($mountedByScript -and $mountedDrive) {
        try { & mountvol $mountedDrive /D 2>$null | Out-Null } catch { }
    }
    if (-not $NoPause) {
        Write-Host ""
        [void](Read-Host "Press Enter to close")
    }
}
exit $exitCode
