<#
.SYNOPSIS
    Queries Ymir's embedded Xbox UWP REST diagnostic & remote-control probe server using `.env`.
.DESCRIPTION
    Reads `XBOX_IP` and `YMIR_PROBE_PORT` from the repository root `.env` file and queries one or all
    REST diagnostic endpoints (`/api/health`, `/api/boot`, `/api/perf`, `/api/pacing`, `/api/audio`, `/api/cd`,
    `/api/cd/probe`, `/api/cd/boot`, `/api/catalog`, `/api/catalog/probe`, `/api/control`, `/api/logs`).
.EXAMPLE
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint boot
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint boot -Watch
    pwsh scripts/uwp/probe-xbox.ps1
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint cd-probe
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint catalog-probe
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint control -Action boot_cd
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint control -Action launch -Index 0
    pwsh scripts/uwp/probe-xbox.ps1 -Endpoint logs -Lines 150
#>
[CmdletBinding()]
param(
    [ValidateSet('all', 'health', 'boot', 'perf', 'pacing', 'audio', 'cd', 'cd-probe', 'cd-boot', 'catalog', 'catalog-probe', 'logs', 'reset', 'refresh-catalog', 'control')]
    [string]$Endpoint = 'all',
    [string]$Action = '',
    [int]$Index = 0,
    [string]$XboxIp = '',
    [int]$Port = 0,
    [int]$Lines = 150,
    [switch]$Force,
    [switch]$Rescan,
    # With -Endpoint boot: print one line every 2 seconds for -WatchSec seconds instead of the full report
    [switch]$Watch,
    [int]$WatchSec = 90,
    [int]$TimeoutSec = 20
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$envFile = Join-Path $repoRoot '.env'

$envMap = @{}
if (Test-Path $envFile) {
    foreach ($line in Get-Content $envFile) {
        $trimmed = $line.Trim()
        if ([string]::IsNullOrWhiteSpace($trimmed) -or $trimmed.StartsWith('#')) {
            continue
        }
        $eq = $trimmed.IndexOf('=')
        if ($eq -gt 0) {
            $k = $trimmed.Substring(0, $eq).Trim()
            $v = $trimmed.Substring($eq + 1).Trim().Trim('"').Trim("'")
            $envMap[$k] = $v
        }
    }
}

if ([string]::IsNullOrWhiteSpace($XboxIp) -and $envMap.ContainsKey('XBOX_IP')) {
    $XboxIp = $envMap['XBOX_IP']
}
if ($Port -le 0 -and $envMap.ContainsKey('YMIR_PROBE_PORT') -and -not [string]::IsNullOrWhiteSpace($envMap['YMIR_PROBE_PORT'])) {
    $Port = [int]$envMap['YMIR_PROBE_PORT']
}
if ($Port -le 0) {
    $Port = 8765
}

if ([string]::IsNullOrWhiteSpace($XboxIp)) {
    Write-Error "XBOX_IP is not set. Fill in XBOX_IP in '$envFile' (copied from .env.template) or pass -XboxIp."
    exit 1
}

$baseUrl = "http://${XboxIp}:${Port}"

function Invoke-Probe([string]$Method, [string]$Path) {
    $url = "${baseUrl}${Path}"
    Write-Host "=== $Method $url ===" -ForegroundColor Cyan
    $resp = Invoke-WebRequest -Method $Method -Uri $url -UseBasicParsing -TimeoutSec $TimeoutSec
    Write-Output $resp.Content
}

function Watch-Boot {
    $deadline = (Get-Date).AddSeconds($WatchSec)
    while ((Get-Date) -lt $deadline) {
        try {
            $b = Invoke-RestMethod -Uri "${baseUrl}/api/boot" -TimeoutSec 5
            $pc = if ($b.masterSH2.sampled) { $b.masterSH2.hottest[0].pc } else { '-' }
            '{0:HH:mm:ss} {1,7:N1}s {2,-16} {3,-15} cd={4} fad={5} sectors={6} errors={7} pc={8} file={9}' -f (Get-Date),
                $b.secondsSinceReset, $b.verdict, $b.phase, $b.cdblock.status, $b.cdblock.fad, $b.cdblock.sectorsRead,
                $b.cdblock.readErrors, $pc, $b.cdblock.lastFile
        } catch {
            '{0:HH:mm:ss} no answer: {1}' -f (Get-Date), $_.Exception.Message
        }
        Start-Sleep -Seconds 2
    }
}

switch ($Endpoint) {
    'all' {
        Invoke-Probe 'GET' '/api/health'
        Invoke-Probe 'GET' '/api/boot'
        Invoke-Probe 'GET' '/api/pacing'
        Invoke-Probe 'GET' '/api/audio'
        Invoke-Probe 'GET' '/api/cd'
        Invoke-Probe 'GET' '/api/catalog'
    }
    'health'        { Invoke-Probe 'GET' '/api/health' }
    'boot'          { if ($Watch) { Watch-Boot } else { Invoke-Probe 'GET' '/api/boot' } }
    'perf'          { Invoke-Probe 'GET' '/api/perf' }
    'pacing'        { Invoke-Probe 'GET' '/api/pacing' }
    'audio'         { Invoke-Probe 'GET' '/api/audio' }
    'cd'            { Invoke-Probe 'GET' '/api/cd' }
    'cd-probe'      { Invoke-Probe 'POST' '/api/cd/probe' }
    'cd-boot'       { Invoke-Probe 'POST' '/api/cd/boot' }
    'catalog'       { Invoke-Probe 'GET' '/api/catalog' }
    'catalog-probe' { Invoke-Probe 'POST' '/api/catalog/probe' }
    'logs'          { Invoke-Probe 'GET' "/api/logs?lines=$Lines&format=text" }
    'reset'         { Invoke-Probe 'POST' '/api/cd/reset-stats' }
    'refresh-catalog' {
        $qs = @()
        if ($Force)  { $qs += 'force=1' }
        if ($Rescan) { $qs += 'rescan=1' }
        $suffix = if ($qs.Count -gt 0) { '?' + ($qs -join '&') } else { '' }
        Invoke-Probe 'POST' "/api/catalog/refresh${suffix}"
    }
    'control' {
        if ([string]::IsNullOrWhiteSpace($Action)) {
            Write-Error "Pass -Action (home|library|load_disc|desktop|pause|resume|reset|hard_reset|boot_cd|launch)"
            exit 1
        }
        Invoke-Probe 'POST' "/api/control?action=$([uri]::EscapeDataString($Action))&index=$Index"
    }
}
