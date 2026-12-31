<#
.SYNOPSIS
    Optionally builds, installs, and launches Ymir UWP locally on PC without opening Visual Studio.
.EXAMPLE
    pwsh -NoProfile -File scripts/uwp/run.ps1
    pwsh -NoProfile -File scripts/uwp/run.ps1 -Build
    pwsh -NoProfile -File scripts/uwp/run.ps1 -Build -Configuration Debug -NoBump
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [switch]$Build,
    [switch]$NoBump,
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'common.ps1')

if ($Build) {
    $buildArgs = @{ Configuration = $Configuration }
    if ($NoBump) { $buildArgs['NoBump'] = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
}

$found = Find-YmirUwpPackage -Configuration $Configuration
if (-not $found) {
    throw "No Ymir UWP package found for $Configuration; run scripts/uwp/build.ps1 -Configuration $Configuration first."
}

Write-Host "Installing $($found.Msix.Name) ..." -ForegroundColor Cyan
if ($found.Dependencies.Count -gt 0) {
    Add-AppxPackage -Path $found.Msix.FullName -DependencyPath ($found.Dependencies.FullName) -ForceApplicationShutdown
} else {
    Add-AppxPackage -Path $found.Msix.FullName -ForceApplicationShutdown
}
Write-Host "Installed $($found.Msix.Name)." -ForegroundColor Green

if (-not $NoLaunch) {
    $app = Get-AppxPackage -Name 'Ymir.SaturnEmulator.UWP' -ErrorAction SilentlyContinue
    if (-not $app) { throw 'Installed Ymir.SaturnEmulator.UWP package not found.' }
    Start-Process "shell:AppsFolder\$($app.PackageFamilyName)!App"
    Write-Host "Launched ($($app.PackageFullName))." -ForegroundColor Green
}
