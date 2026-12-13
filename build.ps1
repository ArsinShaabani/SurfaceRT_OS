<#
.SYNOPSIS
    SurfaceRT_OS build for Windows (PowerShell).

.DESCRIPTION
    Runs scripts\build.py, which downloads the pinned ARM toolchain on first use
    (exit code 3 means "toolchain missing"), then builds the loader, the kernel,
    the service modules and the boot images.

.EXAMPLE
    .\build.ps1                 # everything
    .\build.ps1 -Command test   # host test suites
    .\build.ps1 -Command clean
#>

[CmdletBinding()]
param(
    [ValidateSet("all", "boot", "kernel", "services", "image", "sim", "tests",
                 "test", "clean", "doctor", "fetch-toolchain")]
    [string]$Command = "all",
    [ValidateSet("tegra114", "tegra30")]
    [string]$Platform = "tegra114",
    [string]$Python = "python",
    [switch]$UsbPackage,
    [switch]$SkipToolchain
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not (Get-Command $Python -ErrorAction SilentlyContinue)) {
    if (Get-Command py -ErrorAction SilentlyContinue) { $Python = "py" }
    else {
        $py312 = Join-Path $env:LOCALAPPDATA "Programs\Python\Python312\python.exe"
        if (Test-Path $py312) { $Python = $py312 }
        else { throw "Python 3 not found: install it from https://python.org" }
    }
}

$build = Join-Path $root "scripts\build.py"
$extraArgs = @()
if ($Command -in @("all", "kernel", "image")) {
    $extraArgs += @("--platform", $Platform)
}
if ($UsbPackage -and ($Command -in @("all", "image"))) {
    $extraArgs += "--usb-package"
}
& $Python $build $Command @extraArgs
$code = $LASTEXITCODE

if (($code -eq 3) -and (-not $SkipToolchain) -and ($Command -ne "clean")) {
    Write-Host ""
    Write-Host "No ARM toolchain yet - downloading the pinned one (~290 MB, once)."
    & $Python (Join-Path $root "scripts\fetch_toolchain.py")
    if ($LASTEXITCODE -eq 0) {
        & $Python $build $Command @extraArgs
        $code = $LASTEXITCODE
    }
}

exit $code
