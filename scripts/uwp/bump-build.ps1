<#
.SYNOPSIS
    Increments or sets the tracked UWP build number (apps/ymir-sdl3/uwp/build_number.txt).

.DESCRIPTION
    The UWP package version is <Ymir version>.<build number> (for example 0.4.4.1432), and the build number is also
    embedded in the app via YMIR_UWP_BUILD_NUMBER. CMake watches build_number.txt via CMAKE_CONFIGURE_DEPENDS so the
    next configure/build automatically updates Package.appxmanifest and the compiled version strings.

.PARAMETER Set
    Optional explicit build number (0..65535). When omitted, increments the current build number by 1.

.EXAMPLE
    pwsh scripts/uwp/bump-build.ps1
    pwsh scripts/uwp/bump-build.ps1 -Set 1432
#>
param(
    [int]$Set = -1
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

$current = Get-YmirUwpBuildNumber
$next = if ($PSBoundParameters.ContainsKey('Set')) { $Set } else { $current + 1 }
if ($next -lt 0 -or $next -gt 65535) {
    throw "UWP build number must be between 0 and 65535 (got $next)"
}

Set-YmirUwpBuildNumber -BuildNumber $next
$baseVersion = Get-YmirBaseVersion
Write-Host "UWP build number: $current -> $next (package version $baseVersion.$next)" -ForegroundColor Green
