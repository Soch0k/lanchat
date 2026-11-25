# Build the LanChat modern desktop client and the Windows 10/11 NSIS installer.
#
# Required host: Windows 10/11 or Windows Server x64 with:
#   * Visual Studio 2022 / MSVC v143 x64 (cl.exe and nmake.exe in PATH)
#   * Qt 6.8 LTS MSVC2022 x64 with Widgets, Network, WebSockets, Sql, Concurrent
#   * NSIS 3.x (makensis.exe)
#
# Usage (from the repository root):
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows\build-windows10.ps1 `
#       -QtDir C:\Qt\6.8.3\msvc2022_64
#
# Output:
#   dist\windows10\client\LanChat-Setup-Windows10-11-x64.exe
#   dist\windows10\client\SHA256SUMS.txt
#   dist\windows10\client\build-info.txt
#
# Optional signing:
#   set LANCHAT_SIGN_PFX_PASSWORD=...
#   .\scripts\windows\build-windows10.ps1 -QtDir ... -Sign -PfxPath C:\certs\lanchat.pfx `
#       -TimestampUrl http://timestamp.example.local
#
# This script never downloads Qt or NSIS and never invents a version. It
# fails when a prerequisite is missing.

[CmdletBinding()]
param(
    [string]$QtDir = "",
    [string]$Version = "",
    [string]$OutputDir = "",
    [switch]$KeepBuild,
    [switch]$Sign,
    [string]$PfxPath = "",
    [string]$TimestampUrl = $env:LANCHAT_SIGN_TIMESTAMP_URL,
    [string]$SignTool = ""
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot "build-common.ps1")

if ($env:OS -ne "Windows_NT") {
    Fail "this script must run on Windows"
}
if (-not [Environment]::Is64BitOperatingSystem) {
    Fail "64-bit Windows is required"
}
if (-not [Environment]::Is64BitProcess) {
    Fail "run a 64-bit PowerShell process"
}

$RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..\..")).Path
$DesktopDir = Join-Path $RepoRoot "desktop"
$ProjectFile = Join-Path $DesktopDir "lanchat.pro"
$NsiFile = Join-Path $DesktopDir "packaging\windows\lanchat.nsi"
Require-File $ProjectFile "Qt project"
Require-File $NsiFile "NSIS script"

if (-not $Version) {
    $Version = Read-ProVersion $ProjectFile
}
if ($Version -notmatch '^[0-9]+(\.[0-9]+){1,3}$') {
    Fail "invalid -Version '$Version'; expected numeric x.y or x.y.z"
}
$QuadVersion = ConvertTo-QuadVersion $Version

if (-not $OutputDir) {
    $OutputDir = Join-Path $RepoRoot "dist\windows10\client"
}
if (-not [IO.Path]::IsPathRooted($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot $OutputDir
}
$OutputDir = [IO.Path]::GetFullPath($OutputDir)
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$InstallerPath = Join-Path $OutputDir "LanChat-Setup-Windows10-11-x64.exe"

$QtRoot = Resolve-QtRoot $QtDir
$QMake = Join-Path $QtRoot "bin\qmake.exe"
$WinDeployQt = Join-Path $QtRoot "bin\windeployqt.exe"
Require-File $QMake "qmake"
Require-File $WinDeployQt "windeployqt"

$QtVersion = Get-QtVersion $QMake
$QtVersionValue = [version]$QtVersion
if ($QtVersionValue -lt [version]"6.8.0") {
    Fail "Qt 6.8 or newer is required; found $QtVersion at $QtRoot"
}
$XSpec = Get-QtXSpec $QMake
if ($XSpec -notlike "win32-msvc*") {
    Fail "Qt must be an MSVC build (win32-msvc*); found QMAKE_XSPEC=$XSpec"
}
Write-Step "Qt $QtVersion (MSVC build) at $QtRoot"

$requiredQtDlls = @(
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Widgets.dll",
    "Qt6Network.dll",
    "Qt6WebSockets.dll",
    "Qt6Sql.dll",
    "Qt6Concurrent.dll"
)
foreach ($dll in $requiredQtDlls) {
    Require-File (Join-Path $QtRoot "bin\$dll") "Qt module $dll"
}
Require-PeMachine (Join-Path $QtRoot "bin\Qt6Core.dll") 0x8664 "x64"

Require-File (Join-Path $QtRoot "plugins\platforms\qwindows.dll") "Qt Windows platform plugin"
Require-File (Join-Path $QtRoot "plugins\sqldrivers\qsqlite.dll") "Qt SQLite driver"

$tlsPlugins = @(
    (Join-Path $QtRoot "plugins\tls\qschannelbackend.dll"),
    (Join-Path $QtRoot "plugins\tls\qopensslbackend.dll")
)
$tlsPlugin = $tlsPlugins | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
if (-not $tlsPlugin) {
    Fail "no Qt TLS backend plugin found under $QtRoot\plugins\tls (expected qschannelbackend.dll or qopensslbackend.dll)"
}
Write-Step "Qt TLS backend: $tlsPlugin"

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $cl) {
    Fail "cl.exe not found. Use the 'x64 Native Tools Command Prompt for VS 2022' or run ilammy/msvc-dev-cmd before this script."
}
$nmake = Get-Command nmake.exe -ErrorAction SilentlyContinue
if (-not $nmake) {
    Fail "nmake.exe not found. Initialise the MSVC x64 environment first."
}

$clText = (& cmd.exe /c "cl 2>&1" | Out-String)
$clMatch = [regex]::Match($clText, "19\.\d+\.\d+")
if (-not $clMatch.Success) {
    Fail "cannot determine the MSVC compiler version from: $clText"
}
$MsvcVersion = $clMatch.Value
if ([version]($MsvcVersion + ".0") -lt [version]"19.30.0") {
    Fail "MSVC 2022 (19.3x) is required for the modern client; found $MsvcVersion"
}
Write-Step "MSVC $MsvcVersion, nmake $($nmake.Source)"

$Makensis = Find-Nsis
Write-Step "NSIS: $Makensis"

if ($Sign) {
    Require-File $PfxPath "PFX certificate"
    if (-not $TimestampUrl) {
        Fail "-TimestampUrl or LANCHAT_SIGN_TIMESTAMP_URL is required with -Sign"
    }
    $SignTool = Find-SignTool $SignTool
    Write-Step "Code signing enabled: $SignTool"
}
elseif ($PfxPath -or $SignTool) {
    Write-Warning "-PfxPath/-SignTool ignored without -Sign"
}

$BuildDir = Join-Path ([IO.Path]::GetTempPath()) ("lanchat-win10-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$PayloadDir = Join-Path $BuildDir "payload"
$success = $false

try {
    Write-Step "qmake release build"
    Push-Location $BuildDir
    try {
        & $QMake $ProjectFile -spec win32-msvc "CONFIG+=release" "CONFIG-=debug" "CONFIG-=debug_and_release"
        if ($LASTEXITCODE -ne 0) {
            Fail "qmake failed with exit code $LASTEXITCODE"
        }

        $releaseMakefile = Join-Path $BuildDir "Makefile.Release"
        if (Test-Path -LiteralPath $releaseMakefile -PathType Leaf) {
            & $nmake.Source /NOLOGO /f $releaseMakefile
        }
        else {
            & $nmake.Source /NOLOGO
        }
        if ($LASTEXITCODE -ne 0) {
            Fail "nmake failed with exit code $LASTEXITCODE"
        }
    }
    finally {
        Pop-Location
    }

    $exe = Get-ChildItem -LiteralPath $BuildDir -Filter "lanchat.exe" -Recurse -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if (-not $exe) {
        Fail "lanchat.exe was not produced under $BuildDir"
    }
    Require-PeMachine $exe.FullName 0x8664 "x64"
    Write-Step "Built $($exe.FullName)"

    New-Item -ItemType Directory -Force -Path $PayloadDir | Out-Null
    $payloadExe = Join-Path $PayloadDir "lanchat.exe"
    Copy-Item -LiteralPath $exe.FullName -Destination $payloadExe -Force

    Write-Step "windeployqt"
    & $WinDeployQt --release --no-translations --no-system-d3d-compiler --no-opengl-sw --compiler-runtime $payloadExe
    if ($LASTEXITCODE -ne 0) {
        Fail "windeployqt failed with exit code $LASTEXITCODE"
    }
    # QtConcurrent::run is template-only and windeployqt may omit the thin
    # Qt6Concurrent.dll even though the module is linked. Ship it explicitly.
    $concurrentDll = Join-Path $QtRoot "bin\Qt6Concurrent.dll"
    if (Test-Path -LiteralPath $concurrentDll -PathType Leaf) {
        Copy-Item -LiteralPath $concurrentDll -Destination $PayloadDir -Force
    }

    $requiredPayload = @(
        "lanchat.exe",
        "Qt6Core.dll",
        "Qt6Gui.dll",
        "Qt6Widgets.dll",
        "Qt6Network.dll",
        "Qt6WebSockets.dll",
        "Qt6Sql.dll",
        "Qt6Concurrent.dll",
        "platforms\qwindows.dll",
        "sqldrivers\qsqlite.dll"
    )
    foreach ($item in $requiredPayload) {
        Require-File (Join-Path $PayloadDir $item) "deployed payload file"
    }

    $deployedTls = @(
        (Join-Path $PayloadDir "tls\qschannelbackend.dll"),
        (Join-Path $PayloadDir "tls\qopensslbackend.dll")
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if (-not $deployedTls) {
        Fail "windeployqt did not deploy a TLS backend under payload\tls"
    }

    # windeployqt --compiler-runtime can silently skip the VC++ runtime when it
    # cannot locate the Visual Studio redist directory. Copy the x64 CRT from
    # the VC redist tree (or, as a last resort, from the build machine's
    # System32) so the installer works on a clean Windows installation.
    $vcRuntime = @("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll")
    $missingRuntime = @()
    foreach ($dll in $vcRuntime) {
        if (-not (Test-Path -LiteralPath (Join-Path $PayloadDir $dll) -PathType Leaf)) {
            $missingRuntime += $dll
        }
    }
    if ($missingRuntime.Count -gt 0) {
        $redistRoots = @()
        if ($env:VCToolsRedistDir) {
            $redistRoots += $env:VCToolsRedistDir
        }
        if ($env:VCINSTALLDIR) {
            $redistRoots += (Join-Path $env:VCINSTALLDIR "Redist\MSVC")
        }
        $crtDir = $null
        foreach ($root in $redistRoots) {
            if (-not (Test-Path -LiteralPath $root -PathType Container)) {
                continue
            }
            $crtDir = Get-ChildItem -LiteralPath $root -Directory -Recurse -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -like "Microsoft.VC*.CRT" -and $_.FullName -match '\\x64\\' } |
                Sort-Object FullName -Descending |
                Select-Object -First 1
            if ($crtDir) {
                break
            }
        }
        if ($crtDir) {
            Write-Step "VC++ runtime: $($crtDir.FullName)"
            Get-ChildItem -LiteralPath $crtDir.FullName -Filter "*.dll" -File |
                Copy-Item -Destination $PayloadDir -Force
        }
        foreach ($dll in $vcRuntime) {
            $target = Join-Path $PayloadDir $dll
            if (Test-Path -LiteralPath $target -PathType Leaf) {
                continue
            }
            $systemCopy = Join-Path $env:SystemRoot "System32\$dll"
            if (Test-Path -LiteralPath $systemCopy -PathType Leaf) {
                Copy-Item -LiteralPath $systemCopy -Destination $target -Force
            }
        }
        $missingRuntime = @($vcRuntime | Where-Object {
            -not (Test-Path -LiteralPath (Join-Path $PayloadDir $_) -PathType Leaf)
        })
    }
    if ($missingRuntime.Count -gt 0) {
        Write-Warning ("app-local VC++ runtime missing: {0}. Install the Microsoft Visual C++ 2015-2022 Redistributable (x64) on target machines or rebuild windeployqt output." -f ($missingRuntime -join ", "))
    }

    $qrencode = Get-ChildItem -LiteralPath $PayloadDir -Filter "qrencode*.dll" -File -ErrorAction SilentlyContinue
    if (-not $qrencode) {
        Write-Host "note: libqrencode is not deployed; QR pairing falls back to a text payload"
    }

    $unwanted = Get-ChildItem -LiteralPath $PayloadDir -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match "^Qt6(WebEngine|Qml|Quick)" }
    if ($unwanted) {
        Write-Warning ("unexpected Qt modules in payload: {0}" -f (($unwanted | ForEach-Object { $_.Name }) -join ", "))
    }

    if ($Sign) {
        Invoke-CodeSign -SignTool $SignTool -FilePath $payloadExe -PfxPath $PfxPath -TimestampUrl $TimestampUrl
    }

    Write-Step "makensis"
    $makensisArgs = @(
        "/V2",
        "/DVERSION=$Version",
        "/DVERSION_QUAD=$QuadVersion",
        "/DPAYLOAD_DIR=$PayloadDir",
        "/DOUTFILE=$InstallerPath",
        $NsiFile
    )
    & $Makensis @makensisArgs
    if ($LASTEXITCODE -ne 0) {
        Fail "makensis failed with exit code $LASTEXITCODE"
    }
    Require-File $InstallerPath "installer"
    if ((Get-Item -LiteralPath $InstallerPath).Length -le 0) {
        Fail "installer is empty: $InstallerPath"
    }

    if ($Sign) {
        Invoke-CodeSign -SignTool $SignTool -FilePath $InstallerPath -PfxPath $PfxPath -TimestampUrl $TimestampUrl
    }

    $installerHash = Get-Sha256 $InstallerPath
    $payloadHash = Get-Sha256 $payloadExe
    Write-Checksums -Directory $OutputDir -Files @($InstallerPath)
    $signedValue = if ($Sign) { "yes" } else { "no" }

    $buildInfo = @(
        "product=lanchat-modern-desktop",
        "version=$Version",
        "target=windows10/11-x64",
        "installer=LanChat-Setup-Windows10-11-x64.exe",
        "installer_size_bytes=$((Get-Item -LiteralPath $InstallerPath).Length)",
        "installer_sha256=$installerHash",
        "payload_exe_sha256=$payloadHash",
        "qt_version=$QtVersion",
        "qt_dir=$QtRoot",
        "msvc_version=$MsvcVersion",
        "signed=$signedValue",
        "build_time_utc=$([DateTime]::UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ"))",
        "source_commit=$(Get-GitCommit $RepoRoot)",
        "source_root=$RepoRoot",
        "build_script=scripts/windows/build-windows10.ps1",
        "runtime_tested_on_windows=no",
        "minimum_windows=Windows 10 x64"
    )
    Write-Utf8Lines (Join-Path $OutputDir "build-info.txt") $buildInfo

    $success = $true
    Write-Step "done"
    Write-Host "installer: $InstallerPath"
    Write-Host "sha256:    $installerHash"
    Write-Host "checksums: $(Join-Path $OutputDir 'SHA256SUMS.txt')"
    Write-Host "info:      $(Join-Path $OutputDir 'build-info.txt')"
}
finally {
    if ($success -and -not $KeepBuild) {
        Remove-Item -LiteralPath $BuildDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    elseif (-not $success) {
        Write-Host "build directory kept for diagnostics: $BuildDir"
    }
}
