# Collect LanChat release assets with explicit platform names.
#
# Usage (from the repository root on Windows):
#   powershell -NoProfile -ExecutionPolicy Bypass `
#     -File scripts\windows\collect-release.ps1 -Version 0.4.0
#
# Produces dist\release\:
#   LanChat-Setup-Windows10-11-x64.exe
#   LanChat-Setup-Windows7-x64.exe
#   LanChat-Server-Windows-x64.exe
#   LanChat-Android-10plus-debug.apk
#   SHA256SUMS.txt
#
# The Android file is intentionally marked "debug"; a signed release APK must
# get a different name (LanChat-Android-10plus-release.apk) when available.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [string]$Windows10Installer = "",
    [string]$Windows7Installer = "",
    [string]$ServerExe = "",
    [string]$AndroidApk = "",
    [string]$OutputDir = "",
    [switch]$AllowMissingWindows7
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

if ($Version -notmatch '^[0-9]+(\.[0-9]+){1,3}$') {
    throw "invalid -Version '$Version'; expected numeric x.y or x.y.z"
}

$RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..\..")).Path
function Resolve-InputPath([string]$Path, [string]$DefaultRelative) {
    if (-not $Path) {
        $Path = Join-Path $RepoRoot $DefaultRelative
    }
    elseif (-not [IO.Path]::IsPathRooted($Path)) {
        $Path = Join-Path $RepoRoot $Path
    }
    return [IO.Path]::GetFullPath($Path)
}

$Windows10Installer = Resolve-InputPath $Windows10Installer "dist\windows10\client\LanChat-Setup-Windows10-11-x64.exe"
$Windows7Installer = Resolve-InputPath $Windows7Installer "dist\windows7\client\LanChat-Setup-Windows7-x64.exe"
$ServerExe = Resolve-InputPath $ServerExe "dist\windows10\server\lanchat-server.exe"
$AndroidApk = Resolve-InputPath $AndroidApk "android\app\build\outputs\apk\debug\app-debug.apk"
if (-not $OutputDir) {
    $OutputDir = Join-Path $RepoRoot "dist\release"
}
elseif (-not [IO.Path]::IsPathRooted($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot $OutputDir
}
$OutputDir = [IO.Path]::GetFullPath($OutputDir)

function Require-Input([string]$Path, [string]$Label) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Label not found: $Path"
    }
    if ((Get-Item -LiteralPath $Path).Length -le 0) {
        throw "$Label is empty: $Path"
    }
}

Require-Input $Windows10Installer "Windows 10/11 installer"
Require-Input $ServerExe "Windows server"
Require-Input $AndroidApk "Android APK"
if (-not $AllowMissingWindows7) {
    Require-Input $Windows7Installer "Windows 7 installer (use -AllowMissingWindows7 only for an interim test release)"
}
elseif (-not (Test-Path -LiteralPath $Windows7Installer -PathType Leaf)) {
    Write-Warning "Windows 7 installer is missing; release will not contain a Win7 build."
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$assets = New-Object System.Collections.Generic.List[object]
function Add-Asset([string]$Source, [string]$Name) {
    $destination = Join-Path $OutputDir $Name
    Copy-Item -LiteralPath $Source -Destination $destination -Force
    $assets.Add([pscustomobject]@{
        Name = $Name
        Path = $destination
        Size = (Get-Item -LiteralPath $destination).Length
        Sha256 = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
    })
}

Add-Asset $Windows10Installer "LanChat-Setup-Windows10-11-x64.exe"
if (Test-Path -LiteralPath $Windows7Installer -PathType Leaf) {
    Add-Asset $Windows7Installer "LanChat-Setup-Windows7-x64.exe"
}
Add-Asset $ServerExe "LanChat-Server-Windows-x64.exe"
Add-Asset $AndroidApk "LanChat-Android-10plus-debug.apk"

$sumsPath = Join-Path $OutputDir "SHA256SUMS.txt"
$lines = $assets | ForEach-Object { "$($_.Sha256)  $($_.Name)" }
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllLines($sumsPath, $lines, $utf8)

Write-Host ""
Write-Host "Release assets for v$Version in $OutputDir"
foreach ($asset in $assets) {
    Write-Host ("  {0,-42} {1,12} B  {2}" -f $asset.Name, $asset.Size, $asset.Sha256)
}
Write-Host ("  {0,-42} {1,12}   {2}" -f "SHA256SUMS.txt", "", (Get-FileHash -LiteralPath $sumsPath -Algorithm SHA256).Hash.ToLowerInvariant())
Write-Host ""
Write-Host "Upload with explicit platform names:"
Write-Host "  gh release create v$Version --repo Soch0k/lanchat --title `"LanChat v$Version`" --notes-file RELEASE_NOTES_v$Version.md $OutputDir\*"
Write-Host ""
Write-Host "For an interim release without Win7 add -AllowMissingWindows7 and state that Win7 is not included."
