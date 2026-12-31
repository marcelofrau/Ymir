<#
.SYNOPSIS
    Queries and controls Ymir UWP on an Xbox in Dev Mode via Device Portal (:11443).

.DESCRIPTION
    Reads XBOX_IP, XBOX_PORT (default 11443), XBOX_USER, and XBOX_PASS from .env
    at the repo root (falling back to scripts/uwp/xbox.env), or accepts parameters directly.

.EXAMPLE
    pwsh -NoProfile -File scripts/uwp/xbox.ps1
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action status
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action logs -Lines 200
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action logs -List
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action logs -Out out/ymir-uwp.log
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action launch
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action stop
    pwsh -NoProfile -File scripts/uwp/xbox.ps1 -Action uninstall
#>
[CmdletBinding()]
param(
    [ValidateSet('status', 'logs', 'launch', 'stop', 'uninstall')]
    [string]$Action = 'status',
    [int]$Lines = 150,
    [string]$File = 'ymir-uwp.log',
    [string]$Out = '',
    [switch]$List,
    [string]$XboxIp = $env:XBOX_IP,
    [int]$PortalPort = 11443,
    [string]$User = $env:XBOX_USER,
    [string]$Pass = $env:XBOX_PASS
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$pkgName = 'Ymir.SaturnEmulator.UWP'
$exeName = 'ymir-sdl3.exe'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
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

$base = "https://${XboxIp}:${PortalPort}"
$auth = if ($User) { @('-u', "${User}:${Pass}") } else { @() }

function Get-CsrfArgs {
    $hdr = (& curl.exe -s -k --connect-timeout 10 @auth -D - -o NUL "$base/api/os/info") -join "`n"
    if ($hdr -notmatch 'HTTP/[\d.]+\s+200') {
        throw "Failed to reach Device Portal at $base."
    }
    if ($hdr -match 'CSRF-Token=([^;\r\n]+)') {
        return @('-H', "X-CSRF-Token: $($Matches[1])", '-H', "Cookie: CSRF-Token=$($Matches[1])")
    }
    return @()
}

function Get-AppPackage {
    $json = ((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/app/packagemanager/packages") -join "`n") | ConvertFrom-Json
    return $json.InstalledPackages | Where-Object {
        ($null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*") -or
        ($null -ne $_.PSObject.Properties['PackageFamilyName'] -and $_.PackageFamilyName -like "${pkgName}*")
    } | Select-Object -First 1
}

function Get-RealPfn($pkg) {
    if ($null -ne $pkg.PSObject.Properties['PackageRelativeId'] -and $pkg.PackageRelativeId -match '^([^!]+)!') {
        return $Matches[1]
    }
    return $pkg.PackageFamilyName
}

switch ($Action) {
    'status' {
        $os = ((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/os/info") -join "`n") | ConvertFrom-Json
        $platform = if ($null -ne $os.PSObject.Properties['Platform']) { $os.Platform }
                    elseif ($null -ne $os.PSObject.Properties['PlatformName']) { $os.PlatformName }
                    else { 'Xbox' }
        Write-Host "=== Xbox ($base) ===" -ForegroundColor Cyan
        Write-Host "  Device : $($os.ComputerName) ($platform)"
        Write-Host "  OS     : $($os.OsEdition) $($os.OsVersion)"

        $pkg = Get-AppPackage
        Write-Host "`n=== Ymir Package ===" -ForegroundColor Cyan
        if ($pkg) {
            Write-Host "  FullName   : $($pkg.PackageFullName)" -ForegroundColor Green
            Write-Host "  PFN        : $(Get-RealPfn $pkg)"
            Write-Host "  AppId      : $($pkg.PackageRelativeId)"
        } else {
            Write-Host "  Not installed." -ForegroundColor Yellow
        }

        Write-Host "`n=== Process ===" -ForegroundColor Cyan
        $procs = (((& curl.exe -s -k --connect-timeout 10 @auth "$base/api/resourcemanager/processes") -join "`n") | ConvertFrom-Json).Processes
        $running = @($procs | Where-Object {
            ($null -ne $_.PSObject.Properties['PackageFullName'] -and $_.PackageFullName -like "${pkgName}_*") -or
            ($null -ne $_.PSObject.Properties['ImageName'] -and $_.ImageName -eq $exeName)
        })
        if ($running.Count -gt 0) {
            foreach ($p in $running) {
                $wsBytes = if ($null -ne $p.PSObject.Properties['WorkingSetSize']) { $p.WorkingSetSize }
                           elseif ($null -ne $p.PSObject.Properties['WorkingSet']) { $p.WorkingSet }
                           else { 0 }
                $privBytes = if ($null -ne $p.PSObject.Properties['PrivateWorkingSet']) { $p.PrivateWorkingSet } else { 0 }
                $wsMb = [math]::Round($wsBytes / 1MB, 1)
                $privMb = [math]::Round($privBytes / 1MB, 1)
                Write-Host "  RUNNING PID=$($p.ProcessId) Image=$($p.ImageName) WorkingSet=${wsMb}MB Private=${privMb}MB" -ForegroundColor Green
            }
        } else {
            Write-Host "  Not running." -ForegroundColor DarkGray
        }
    }

    'logs' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw "$pkgName is not installed on the console." }
        $pfnEnc = [Uri]::EscapeDataString($pkg.PackageFullName)
        $logDir = '\RoamingState\Ymir\Ymir'
        $pathEnc = [Uri]::EscapeDataString($logDir)

        if ($List) {
            foreach ($dir in @('\LocalState', $logDir)) {
                $enc = [Uri]::EscapeDataString($dir)
                $url = "$base/api/filesystem/apps/files?knownfolderid=LocalAppData&packagefullname=$pfnEnc&path=$enc"
                $raw = (& curl.exe -s -k @auth $url) -join "`n"
                if (-not $raw) { continue }
                $res = $raw | ConvertFrom-Json
                if ($null -eq $res.PSObject.Properties['Items']) { continue }
                Write-Host "=== $dir ($($pkg.PackageFullName)) ===" -ForegroundColor Cyan
                foreach ($item in $res.Items) {
                    $kb = [math]::Round($item.FileSize / 1KB, 1)
                    Write-Host ("  {0,-42} {1,8} KB" -f $item.Name, $kb)
                }
            }
            break
        }

        $fileEnc = [Uri]::EscapeDataString($File)
        # SDL_GetPrefPath maps under RoamingState\Ymir\Ymir on UWP; fall back to LocalState.
        $candidates = @($logDir, '\LocalState')
        $downloaded = $false
        $destFile = if ($Out) { $Out } else { [IO.Path]::GetTempFileName() }
        if ($Out) {
            $dir = Split-Path -Parent $Out
            if ($dir) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
        }
        try {
            foreach ($cand in $candidates) {
                $cEnc = [Uri]::EscapeDataString($cand)
                $url = "$base/api/filesystem/apps/file?knownfolderid=LocalAppData&filename=$fileEnc&packagefullname=$pfnEnc&path=$cEnc"
                $code = & curl.exe -s -k -w '%{http_code}' @auth -o $destFile $url
                if ($code -eq '200') { $downloaded = $true; break }
            }
            if (-not $downloaded) {
                throw "Failed to download $File. Use -List to inspect available files, or use scripts/uwp/probe-xbox.ps1 -Endpoint logs."
            }
            if ($Out) {
                $len = (Get-Item $Out).Length
                Write-Host "Saved $File -> $Out ($len B)" -ForegroundColor Green
            } else {
                $content = Get-Content -Path $destFile -Tail $Lines
                Write-Host "=== $File (last $Lines lines) ===" -ForegroundColor Cyan
                $content | ForEach-Object { Write-Output $_ }
            }
        } finally {
            if (-not $Out) { Remove-Item -LiteralPath $destFile -Force -ErrorAction SilentlyContinue }
        }
    }

    'launch' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw "$pkgName is not installed on the console." }
        $csrfArgs = Get-CsrfArgs
        $appId = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageRelativeId)))
        $pfn = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName)))
        $out = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -H 'Content-Length: 0' -X POST "$base/api/taskmanager/app?appid=$appId&package=$pfn") -join "`n"
        if ($out -notmatch 'HTTP_CODE:20[024]') {
            throw "Launch failed: $($out.Trim())"
        }
        Write-Host "Launched: $($pkg.PackageFullName)" -ForegroundColor Green
    }

    'stop' {
        $pkg = Get-AppPackage
        if (-not $pkg) { throw "$pkgName is not installed on the console." }
        $csrfArgs = Get-CsrfArgs
        $pfn = [Uri]::EscapeDataString([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName)))
        & curl.exe -s -k @auth @csrfArgs -X DELETE "$base/api/taskmanager/app?package=$pfn" | Out-Null
        Write-Host "Stopped: $($pkg.PackageFullName)" -ForegroundColor Green
    }

    'uninstall' {
        $pkg = Get-AppPackage
        if (-not $pkg) { Write-Host "$pkgName is not installed." -ForegroundColor Yellow; break }
        $csrfArgs = Get-CsrfArgs
        $pfn = [Uri]::EscapeDataString($pkg.PackageFullName)
        $out = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @auth @csrfArgs -X DELETE "$base/api/app/packagemanager/package?package=$pfn") -join "`n"
        if ($out -notmatch 'HTTP_CODE:20[024]') { throw "Uninstall failed: $out" }
        Write-Host "Uninstalled: $($pkg.PackageFullName)" -ForegroundColor Green
    }
}
