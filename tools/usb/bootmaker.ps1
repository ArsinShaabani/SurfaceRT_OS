<#
.SYNOPSIS
    SurfaceRT_OS Smart Dual-Boot Maker for Windows RT 8.1 (Surface 2 / Surface RT)
.DESCRIPTION
    Safely inspects internal eMMC partitions, shrinks C: to create a dedicated
    4 GB FAT32 partition ("SRTOS", drive R:) at the end of the disk, copies
    SurfaceRT_OS + ROMS + Wi-Fi firmware, registers a clean SECOND boot entry
    inside Windows' own BCD (NEVER overwrites Windows bootmgfw.efi!), and drops
    a 1-Click Desktop shortcut ("Boot SurfaceRT_OS Now") that uses one-shot
    `bcdedit /bootsequence` so SurfaceRT_OS boots in ~3 seconds and the next
    reboot automatically returns to Windows RT 8.1!
#>

$ErrorActionPreference = "Stop"
$EntryDesc = "SurfaceRT_OS"

function Pause-Key {
    Write-Host ""
    Read-Host "Press Enter to continue" | Out-Null
}

function Assert-Admin {
    $p = New-Object Security.Principal.WindowsPrincipal(
        [Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "Administrator privileges required! Right-click SurfaceRT_OS-BootMaker.cmd -> Run as Administrator."
    }
}

function Find-SourceDir {
    $here = Split-Path -Parent $MyInvocation.MyCommand.Path
    foreach ($cand in @($here, (Split-Path -Parent $here), (Join-Path $here "..\.."))) {
        if ($cand -and (Test-Path (Join-Path $cand "SRTOS\KERNEL.ELF"))) {
            return (Resolve-Path $cand).Path
        }
    }
    throw "Could not find SRTOS\KERNEL.ELF next to bootmaker.ps1. Extract SurfaceRT_OS-USB-FILES.zip first!"
}

function Get-SecureBootState {
    try {
        $v = (Get-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State" `
              -Name UEFISecureBootEnabled -ErrorAction Stop).UEFISecureBootEnabled
        return "$v"
    } catch {
        return "unknown"
    }
}

function Get-SrtosPartitionLetter {
    $vols = Get-WmiObject Win32_LogicalDisk -Filter "DriveType=3"
    foreach ($v in $vols) {
        if ($v.VolumeName -eq "SRTOS" -or (Test-Path "$($v.DeviceID)\SRTOS\KERNEL.ELF")) {
            return $v.DeviceID.TrimEnd(':')
        }
    }
    return $null
}

function Get-FreeDriveLetter {
    foreach ($c in @("R", "S", "T", "U", "V", "W", "Y", "Z")) {
        if (-not (Test-Path "${c}:\")) { return $c }
    }
    return "R"
}

function Find-SrtosBcdGuid {
    $out = & bcdedit /enum all 2>$null
    if (-not $out) { return $null }
    for ($i = 0; $i -lt $out.Count; $i++) {
        if ($out[$i] -match "^description\s+$EntryDesc\s*$") {
            for ($j = $i; $j -ge 0; $j--) {
                if ($out[$j] -match "^identifier\s+(\{[0-9a-fA-F-]+\})") {
                    return $Matches[1]
                }
                if ($out[$j] -match "^----") { break }
            }
        }
    }
    return $null
}

function Show-DiskSummary {
    Write-Host "================================================================" -ForegroundColor Cyan
    Write-Host "  SurfaceRT_OS v4.2 Smart Dual-Boot Maker (Windows RT 8.1 Safe)" -ForegroundColor White
    Write-Host "================================================================" -ForegroundColor Cyan
    $sb = Get-SecureBootState
    $sbTxt = if ($sb -eq "0") { "OFF (Unlocked - Ready!)" } elseif ($sb -eq "1") { "ON (Unlock with Yahallo first!)" } else { "Unknown ($sb)" }
    $sbCol = if ($sb -eq "0") { "Green" } else { "Yellow" }
    Write-Host "  Secure Boot : $sbTxt" -ForegroundColor $sbCol

    $guid = Find-SrtosBcdGuid
    $part = Get-SrtosPartitionLetter
    Write-Host ("  SRTOS Disk  : " + ($(if ($part) { "${part}:\ (FAT32 Ready)" } else { "Not created yet" }))) -ForegroundColor Cyan
    Write-Host ("  BCD Entry   : " + ($(if ($guid) { "$guid ($EntryDesc)" } else { "Not registered yet" }))) -ForegroundColor Cyan
    Write-Host ""
    Write-Host "  Current Drives on this device:" -ForegroundColor Gray
    Get-WmiObject Win32_LogicalDisk | ForEach-Object {
        $sz = if ($_.Size) { [math]::Round($_.Size / 1GB, 2) } else { 0 }
        $fr = if ($_.FreeSpace) { [math]::Round($_.FreeSpace / 1GB, 2) } else { 0 }
        Write-Host ("    {0,-4} {1,-12} {2,-8} Total: {3,6} GB   Free: {4,6} GB" -f $_.DeviceID, $_.VolumeName, $_.FileSystem, $sz, $fr)
    }
    Write-Host ""
}

function Copy-Tree($srcRoot, $dstRoot) {
    $items = @(
        "EFI\SRTOS\BOOTARM.EFI",
        "EFI\BOOT\BOOTARM.EFI",
        "SRTOS",
        "ROMS",
        "FIRMWARE",
        "SERVICES"
    )
    foreach ($rel in $items) {
        $s = Join-Path $srcRoot $rel
        $d = Join-Path $dstRoot $rel
        if (-not (Test-Path $s)) { continue }
        if ((Get-Item $s).PSIsContainer) {
            New-Item -ItemType Directory -Force -Path $d | Out-Null
            Copy-Item -Path (Join-Path $s "*") -Destination $d -Recurse -Force -ErrorAction SilentlyContinue
        } else {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $d) | Out-Null
            Copy-Item -Path $s -Destination $d -Force
        }
    }
    # Ensure EFI\SRTOS\BOOTARM.EFI always exists
    $targetLoader = Join-Path $dstRoot "EFI\SRTOS\BOOTARM.EFI"
    if (-not (Test-Path $targetLoader)) {
        $alt = Join-Path $srcRoot "EFI\BOOT\BOOTARM.EFI"
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $targetLoader) | Out-Null
        Copy-Item -Path $alt -Destination $targetLoader -Force
    }
}

function Create-OneClickShortcut($driveLetter, $guid) {
    $cmdPath = "${driveLetter}:\SRTOS\Boot-SurfaceRT_OS-Once.cmd"
    $cmdBody = @"
@echo off
:: One-Shot Fast Boot into SurfaceRT_OS (~3 seconds). Next reboot returns to Windows RT!
net session >nul 2>&1
if %errorlevel% neq 0 (
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
echo Setting one-shot next boot to SurfaceRT_OS ($guid)...
bcdedit /bootsequence $guid
if %errorlevel% neq 0 (
    echo [ERROR] bcdedit /bootsequence failed!
    pause
    exit /b 1
)
echo Rebooting into SurfaceRT_OS now (next reboot returns to Windows)...
shutdown /r /t 0
"@
    Set-Content -Path $cmdPath -Value $cmdBody -Encoding ASCII

    # Create Desktop shortcut (.lnk)
    $desk = [Environment]::GetFolderPath("Desktop")
    $lnkPath = Join-Path $desk "Boot SurfaceRT_OS Now.lnk"
    try {
        $ws = New-Object -ComObject WScript.Shell
        $sc = $ws.CreateShortcut($lnkPath)
        $sc.TargetPath = $cmdPath
        $sc.WorkingDirectory = "${driveLetter}:\SRTOS"
        $sc.Description = "1-Click Fast Reboot into SurfaceRT_OS (returns to Windows on next reboot)"
        $sc.IconLocation = "$env:SystemRoot\System32\shell32.dll,238"
        $sc.Save()
        Write-Host "  Desktop shortcut created: $lnkPath" -ForegroundColor Green
    } catch {
        Copy-Item -Force $cmdPath (Join-Path $desk "Boot SurfaceRT_OS Now.cmd")
        Write-Host "  Desktop launcher copied: $desk\Boot SurfaceRT_OS Now.cmd" -ForegroundColor Green
    }
}

function Install-DualBoot($srcDir) {
    $sb = Get-SecureBootState
    if ($sb -eq "1") {
        Write-Host ""
        Write-Host "[WARNING] Secure Boot appears ENABLED (1)!" -ForegroundColor Yellow
        Write-Host "You can still prepare the partition now, but SurfaceRT_OS requires Secure Boot OFF (Yahallo)." -ForegroundColor Yellow
        $yn = Read-Host "Continue anyway? (Y/N)"
        if ($yn -notmatch "^[Yy]") { return }
    }

    $letter = Get-SrtosPartitionLetter
    if (-not $letter) {
        $cDisk = Get-WmiObject Win32_LogicalDisk -Filter "DeviceID='C:'"
        $freeMB = [int][math]::Floor($cDisk.FreeSpace / 1MB)
        Write-Host ""
        Write-Host "Free space on C: = $freeMB MB" -ForegroundColor Cyan
        if ($freeMB -lt 1200) {
            throw "Not enough free space on C: ($freeMB MB). Free at least 1.5 GB first."
        }
        $wantMB = 4096
        if ($freeMB -lt 5500) { $wantMB = [math]::Max(512, [math]::Min(2048, $freeMB - 1024)) }
        $inp = Read-Host "FAT32 partition size in MB at end of internal eMMC [Enter = $wantMB MB]"
        if ($inp -match "^\d+$") { $wantMB = [int]$inp }
        if ($wantMB -lt 256 -or $wantMB -gt ($freeMB - 512)) {
            throw "Invalid size: $wantMB MB (must be between 256 and $($freeMB - 512) MB)."
        }

        $letter = Get-FreeDriveLetter
        Write-Host "Shrinking C: by $wantMB MB and creating FAT32 partition ${letter}: (label SRTOS)..." -ForegroundColor Yellow
        $dpScript = @"
select volume C
shrink desired=$wantMB minimum=256
create partition primary
format fs=fat32 quick label="SRTOS"
assign letter=$letter
exit
"@
        $dpFile = Join-Path $env:TEMP "srtos_diskpart.txt"
        Set-Content -Path $dpFile -Value $dpScript -Encoding ASCII
        $dpOut = & diskpart /s $dpFile 2>&1
        Remove-Item -Force $dpFile -ErrorAction SilentlyContinue
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path "${letter}:\")) {
            Write-Host ($dpOut -join "`n") -ForegroundColor Red
            throw "diskpart failed to create ${letter}:\ (check C: unmovable files or try a smaller size like 1024 MB)."
        }
        Write-Host "Created ${letter}:\ ($wantMB MB FAT32, label SRTOS)!" -ForegroundColor Green
    } else {
        Write-Host "Reusing existing SRTOS FAT32 partition on ${letter}:\" -ForegroundColor Green
    }

    Write-Host "Copying SurfaceRT_OS, ROMS, and Wi-Fi firmware to ${letter}:\ ..." -ForegroundColor Cyan
    Copy-Tree $srcDir "${letter}:\"

    # Remove old SurfaceRT_OS BCD entry if present, then register clean new entry
    $oldGuid = Find-SrtosBcdGuid
    if ($oldGuid) {
        & bcdedit /delete $oldGuid /f | Out-Null
    }
    $createOut = & bcdedit /create /d $EntryDesc /application bootapp 2>&1
    if ($LASTEXITCODE -ne 0 -or -not (($createOut -join " ") -match "(\{[0-9a-fA-F-]+\})")) {
        throw "bcdedit /create failed: $($createOut -join ' ')"
    }
    $guid = $Matches[1]

    & bcdedit /set $guid device "partition=${letter}:" | Out-Null
    & bcdedit /set $guid path "\EFI\SRTOS\BOOTARM.EFI" | Out-Null
    & bcdedit /set $guid nointegritychecks yes | Out-Null
    & bcdedit /set $guid testsigning yes | Out-Null
    & bcdedit /displayorder $guid /addlast | Out-Null

    Set-Content -Path "${letter}:\SRTOS\BCD_GUID.TXT" -Value $guid -Encoding ASCII
    Create-OneClickShortcut $letter $guid

    Write-Host ""
    Write-Host "================================================================" -ForegroundColor Green
    Write-Host "  SUCCESS! Safe Dual-Boot Installed on ${letter}:\ (Windows Safe!)" -ForegroundColor Green
    Write-Host "================================================================" -ForegroundColor Green
    Write-Host "  * Windows RT 8.1 remains the DEFAULT OS (bootmgfw.efi untouched!)" -ForegroundColor White
    Write-Host "  * SurfaceRT_OS BCD Entry : $guid -> ${letter}:\EFI\SRTOS\BOOTARM.EFI" -ForegroundColor Cyan
    Write-Host "  * Copy games anytime to  : ${letter}:\ROMS\ (.NES, .GB, .GBC, .CH8)" -ForegroundColor Cyan
    Write-Host "  * 1-Click Fast Boot      : Double-tap 'Boot SurfaceRT_OS Now' on Desktop!" -ForegroundColor Yellow
    Write-Host "    (Boots SurfaceRT_OS in ~3s; next reboot returns straight to Windows!)" -ForegroundColor Gray
}

function Update-FilesOnly($srcDir) {
    $letter = Get-SrtosPartitionLetter
    if (-not $letter) { throw "No SRTOS partition found! Run Option [1] first." }
    Write-Host "Updating SurfaceRT_OS files on ${letter}:\ from $srcDir ..." -ForegroundColor Cyan
    Copy-Tree $srcDir "${letter}:\"
    $guid = Find-SrtosBcdGuid
    if ($guid) { Create-OneClickShortcut $letter $guid }
    Write-Host "Updated ${letter}:\ successfully!" -ForegroundColor Green
}

function Boot-OnceNow {
    $guid = Find-SrtosBcdGuid
    if (-not $guid) { throw "SurfaceRT_OS BCD entry not found! Run Option [1] first." }
    Write-Host "Setting one-shot next boot to SurfaceRT_OS ($guid)..." -ForegroundColor Yellow
    & bcdedit /bootsequence $guid
    if ($LASTEXITCODE -ne 0) { throw "bcdedit /bootsequence failed!" }
    Write-Host "Rebooting in 3 seconds (next reboot will return to Windows RT)..." -ForegroundColor Green
    & shutdown /r /t 3
}

function Toggle-BootMenu {
    $t = Read-Host "Enter Windows Boot Menu timeout in seconds (0 = instant Windows + use Desktop shortcut, 5 = show 5s Dual-Boot menu)"
    if ($t -notmatch "^\d+$") { throw "Please enter a number like 0 or 5." }
    & bcdedit /timeout $t
    Write-Host "Boot menu timeout set to $t second(s)." -ForegroundColor Green
}

function Uninstall-DualBoot {
    $guid = Find-SrtosBcdGuid
    if ($guid) {
        & bcdedit /delete $guid /f | Out-Null
        Write-Host "Removed BCD entry $guid." -ForegroundColor Green
    } else {
        Write-Host "No SurfaceRT_OS BCD entry found." -ForegroundColor Gray
    }
    $desk = [Environment]::GetFolderPath("Desktop")
    Remove-Item -Force (Join-Path $desk "Boot SurfaceRT_OS Now.lnk") -ErrorAction SilentlyContinue
    Remove-Item -Force (Join-Path $desk "Boot SurfaceRT_OS Now.cmd") -ErrorAction SilentlyContinue
    Write-Host "Windows RT 8.1 boot is clean. (If you want, delete the SRTOS partition in Disk Management to reclaim space.)" -ForegroundColor Cyan
}

try {
    Assert-Admin
    $srcDir = Find-SourceDir
    while ($true) {
        Clear-Host
        Show-DiskSummary
        Write-Host "  [1] Install Safe 4 GB FAT32 Dual-Boot + 1-Click Desktop Shortcut (Recommended)" -ForegroundColor Green
        Write-Host "  [2] Fast Update SurfaceRT_OS Files on Existing SRTOS Partition" -ForegroundColor Cyan
        Write-Host "  [3] Reboot into SurfaceRT_OS RIGHT NOW (One-Shot -> next boot returns to Windows)" -ForegroundColor Yellow
        Write-Host "  [4] Set Boot Menu Timeout (0s silent vs 5s Dual-Boot selector)" -ForegroundColor White
        Write-Host "  [5] Make Fast 3-Second BCD USB Stick (USB Flash Drive Helper)" -ForegroundColor Magenta
        Write-Host "  [6] Uninstall SurfaceRT_OS BCD Entry & Shortcut" -ForegroundColor Red
        Write-Host "  [0] Exit" -ForegroundColor Gray
        Write-Host ""
        $choice = Read-Host "Choose an option [0-6]"
        try {
            switch ($choice) {
                "1" { Install-DualBoot $srcDir; Pause-Key }
                "2" { Update-FilesOnly $srcDir; Pause-Key }
                "3" { Boot-OnceNow; Pause-Key }
                "4" { Toggle-BootMenu; Pause-Key }
                "5" {
                    $usbScript = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "make-bcd-fastboot.ps1"
                    if (Test-Path $usbScript) { & $usbScript } else { Write-Host "make-bcd-fastboot.ps1 not found." -ForegroundColor Red; Pause-Key }
                }
                "6" { Uninstall-DualBoot; Pause-Key }
                "0" { break }
                default { Write-Host "Invalid choice." -ForegroundColor Yellow; Start-Sleep -Seconds 1 }
            }
            if ($choice -eq "0") { break }
        } catch {
            Write-Host ""
            Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
            Pause-Key
        }
    }
} catch {
    Write-Host ""
    Write-Host "[FATAL] $($_.Exception.Message)" -ForegroundColor Red
    Pause-Key
    exit 1
}
