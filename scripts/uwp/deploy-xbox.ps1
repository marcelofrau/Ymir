<#
.SYNOPSIS
    Installs the newest Ymir UWP .msix on an Xbox in Dev Mode
    through the Device Portal (:11443) and launches it.

.DESCRIPTION
    Credentials and console IP come from parameters, environment variables, or a
    gitignored .env at the repo root (XBOX_IP, XBOX_PORT, XBOX_USER, XBOX_PASS),
    with backwards-compatible fallback to scripts/uwp/xbox.env. Never commit .env.

    Tip: the real cold-start test is launching from the Dev Home tile with no
    debugger attached; this script's launch is a convenience, not that test.

.EXAMPLE
    pwsh -NoProfile -File scripts/uwp/deploy-xbox.ps1
    pwsh -NoProfile -File scripts/uwp/deploy-xbox.ps1 -Build
    pwsh -NoProfile -File scripts/uwp/deploy-xbox.ps1 -Build -Configuration Debug -CleanInstall
    pwsh -NoProfile -File scripts/uwp/deploy-xbox.ps1 -NoLaunch
#>
[CmdletBinding()]
param(
    [string]$XboxIp = $env:XBOX_IP,
    [int]$PortalPort = 11443,
    [string]$User = $env:XBOX_USER,
    [string]$Pass = $env:XBOX_PASS,
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [string]$PackagePath = '',
    [switch]$Build,
    [switch]$NoBump,
    [switch]$Launch,
    [switch]$NoLaunch,
    [switch]$CleanInstall
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'common.ps1')

$pkgName = 'Ymir.SaturnEmulator.UWP'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

# Load .env from repo root (preferred) and fall back to legacy scripts/uwp/xbox.env
foreach ($envFile in @((Join-Path $root '.env'), (Join-Path $PSScriptRoot 'xbox.env'))) {
    if (-not (Test-Path $envFile)) { continue }
    foreach ($line in Get-Content $envFile) {
        if ($line -match '^\s*([^#=]+?)\s*=\s*(.*)\s*$') {
            $k = $Matches[1].Trim()
            $v = $Matches[2].Trim().Trim('"').Trim("'")
            if ($k -eq 'XBOX_IP' -and -not $XboxIp) { $XboxIp = $v }
            if ($k -eq 'XBOX_PORT' -and $v -and -not $PSBoundParameters.ContainsKey('PortalPort')) { $PortalPort = [int]$v }
            if ($k -eq 'XBOX_USER' -and -not $User) { $User = $v }
            if ($k -eq 'XBOX_PASS' -and -not $Pass) { $Pass = $v }
        }
    }
}
if (-not $XboxIp) { throw 'Provide -XboxIp or set XBOX_IP in .env (copy from .env.example).' }

if ($Build) {
    $buildArgs = @{ Configuration = $Configuration }
    if ($NoBump) { $buildArgs['NoBump'] = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
}

if ($PackagePath) {
    if (-not (Test-Path -LiteralPath $PackagePath)) { throw "Package not found: $PackagePath" }
    $msix = Get-Item -LiteralPath $PackagePath
} else {
    $found = Find-YmirUwpPackage -Configuration $Configuration
    if (-not $found) {
        throw "No Ymir UWP package found for $Configuration; run scripts/uwp/build.ps1 -Configuration $Configuration first."
    }
    $msix = $found.Msix
}

$base = "https://${XboxIp}:${PortalPort}"
$auth = if ($User) { @('-u', "${User}:${Pass}") } else { @() }

Write-Host "Connecting to Device Portal at $base ..." -ForegroundColor Cyan
$hdr = (& curl.exe -s -k --connect-timeout 10 @auth -D - -o NUL "$base/api/os/info") -join "`n"
if ($hdr -notmatch 'HTTP/[\d.]+\s+200') {
    throw "Failed to reach Device Portal at $base (check Xbox Dev Mode, IP, and credentials). Response: $($hdr -split "`n" | Select-Object -First 1)"
}
$csrf = if ($hdr -match 'CSRF-Token=([^;\r\n]+)') { $Matches[1] } else { '' }
$csrfArgs = if ($csrf) { @('-H', "X-CSRF-Token: $csrf", '-H', "Cookie: CSRF-Token=$csrf") } else { @() }

# Terminate any running Ymir instance cleanly before uploading.
try {
    $procsJson = (& curl.exe -s -k @auth "$base/api/resourcemanager/processes") -join "`n"
    if ($procsJson) {
        $procs = ($procsJson | ConvertFrom-Json).Processes
        $running = $procs | Where-Object {
            ($null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*")
        } | Select-Object -First 1
        if ($running) {
            Write-Host "Stopping running instance: $($running.PackageFullName) ..." -ForegroundColor DarkGray
            $b64Stop = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($running.PackageFullName)))
            & curl.exe -s -k @auth @csrfArgs -X DELETE "$base/api/taskmanager/app?package=$b64Stop" | Out-Null
            Start-Sleep -Seconds 1
        }
    }
} catch {
    Write-Warning "Could not check/stop running instance (continuing): $_"
}

if ($CleanInstall) {
    $pkgsJson = ((& curl.exe -s -k @auth "$base/api/app/packagemanager/packages") -join "`n") | ConvertFrom-Json
    $existing = $pkgsJson.InstalledPackages | Where-Object {
        $null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*"
    } | Select-Object -First 1
    if ($existing) {
        Write-Host "CleanInstall: uninstalling $($existing.PackageFullName) ..." -ForegroundColor Yellow
        $oldEnc = [Uri]::EscapeDataString($existing.PackageFullName)
        & curl.exe -s -k @auth @csrfArgs -X DELETE "$base/api/app/packagemanager/package?package=$oldEnc" | Out-Null
        Start-Sleep -Seconds 2
    }
}

function Wait-DeployState {
    param([int]$MaxSeconds = 120, [switch]$AllowInUse)
    for ($i = 0; $i -lt $MaxSeconds; $i++) {
        Start-Sleep -Seconds 1
        $raw = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth "$base/api/app/packagemanager/state") -join "`n"
        if ($raw -match 'HTTP_CODE:204') { continue }
        if ($raw -match 'HTTP_CODE:200') {
            $body = ($raw -replace "`nHTTP_CODE:.*$", '').Trim()
            if (-not $body) { return 'ok' }
            $state = $body | ConvertFrom-Json
            if ($null -ne $state.PSObject.Properties['Success'] -and $state.Success -eq $true) {
                return 'ok'
            }
            $reason = if ($null -ne $state.PSObject.Properties['Reason']) { [string]$state.Reason } else { $body }
            if ($AllowInUse -and ($reason -match '0x80073D02' -or $state.Code -eq -2147009278)) {
                return 'in-use'
            }
            throw "Device Portal install failed: $reason"
        }
    }
    return 'timeout'
}

# 1. Install x64 framework dependencies sequentially before the main MSIX.
$depsDir = Join-Path $msix.Directory.FullName 'Dependencies\x64'
if (Test-Path $depsDir) {
    $deps = @(Get-ChildItem $depsDir -Filter '*.appx' | Sort-Object Name)
    foreach ($dep in $deps) {
        Write-Host "Ensuring dependency: $($dep.Name) ..." -ForegroundColor DarkGray
        $depEnc = [Uri]::EscapeDataString($dep.Name)
        $depOut = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -X POST "$base/api/app/packagemanager/package?package=$depEnc" -F "file=@$($dep.FullName);filename=$($dep.Name)") -join "`n"
        if ($depOut -notmatch 'HTTP_CODE:20[02]') {
            Write-Warning "Dependency upload $($dep.Name) returned: $($depOut.Trim())"
            continue
        }
        $depRes = Wait-DeployState -MaxSeconds 30 -AllowInUse
        if ($depRes -eq 'in-use') {
            Write-Host "  already installed (in use by shell), skipped." -ForegroundColor DarkGray
        } elseif ($depRes -eq 'ok') {
            Write-Host "  installed." -ForegroundColor DarkGray
        }
    }
}

# 2. Upload the main MSIX as a single-file multipart POST.
$sizeMb = [math]::Round($msix.Length / 1MB, 2)
Write-Host "Uploading $($msix.Name) ($sizeMb MB) to $base ..." -ForegroundColor Cyan
$name = [Uri]::EscapeDataString($msix.Name)
$out = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -X POST "$base/api/app/packagemanager/package?package=$name" -F "file=@$($msix.FullName);filename=$($msix.Name)") -join "`n"
if ($out -notmatch 'HTTP_CODE:20[02]') {
    throw "Upload failed: $out"
}

$ver = if ($msix.Name -match '_(\d+\.\d+\.\d+\.\d+)_') { $Matches[1] } else { '' }
Write-Host "Waiting for $pkgName $ver to register ..." -ForegroundColor Cyan
Wait-DeployState -MaxSeconds 120 | Out-Null

$pkg = $null
for ($i = 0; $i -lt 30 -and -not $pkg; $i++) {
    $json = ((& curl.exe -s -k @auth "$base/api/app/packagemanager/packages") -join "`n") | ConvertFrom-Json
    $pkg = $json.InstalledPackages | Where-Object {
        if ($ver) { $_.PackageFullName -like "${pkgName}_${ver}_*" }
        else { $_.Name -eq $pkgName -or $_.PackageFullName -like "${pkgName}_*" }
    } | Select-Object -First 1
    if (-not $pkg) { Start-Sleep -Seconds 1 }
}
if (-not $pkg) {
    throw "Package $pkgName $ver did not show up in the installed list."
}
Write-Host "Installed: $($pkg.PackageFullName)" -ForegroundColor Green

$shouldLaunch = $Launch -or (-not $NoLaunch)
if ($shouldLaunch) {
    $appId = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageRelativeId)))
    $pfn = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName)))
    $launchOut = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -H 'Content-Length: 0' -X POST "$base/api/taskmanager/app?appid=$appId&package=$pfn") -join "`n"
    if ($launchOut -match 'HTTP_CODE:20[024]') {
        Write-Host 'Launched (also test a cold start from the Dev Home tile with no debugger).' -ForegroundColor Green
    } else {
        Write-Warning "Installed OK, but remote launch returned: $($launchOut.Trim())"
        Write-Host 'Launch Ymir once from the Xbox Dev Home tile to register it for your active user.' -ForegroundColor Yellow
    }
}
