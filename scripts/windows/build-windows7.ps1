# Build the LanChat legacy Windows 7 SP1 x64 client and its NSIS installer.
#
# Required host: Windows x64 build machine with:
#   * Visual Studio 2019 / MSVC v142 x64 (cl.exe 19.2x and nmake.exe in PATH)
#   * Qt 5.15.x MSVC2019 x64, Widgets/Network/WebSockets/Sql/Concurrent
#     (5.15.2 is the last official open-source binary; 5.15.19-lts-lgpl is
#      optional/recommended when the organisation has a matching licence)
#   * OpenSSL DLLs that exactly match the Qt build (libssl/libcrypto)
#   * NSIS 3.x (makensis.exe)
#
# Usage (from the repository root):
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\windows\build-windows7.ps1 `
#       -QtDir C:\Qt\5.15.2\msvc2019_64 -OpenSslDir C:\OpenSSL\1.1.1w\x64
#
# Output:
#   dist\windows7\client\LanChat-Setup-Windows7-x64.exe
#   dist\windows7\client\SHA256SUMS.txt
#   dist\windows7\client\build-info.txt
#
# Never use this artifact on Windows 8/10/11. It is a feature-frozen legacy
# client for Windows 7 SP1 only.

[CmdletBinding()]
param(
    [string]$QtDir = "",
    [string]$OpenSslDir = "",
    [string]$MsvcRuntimeDir = "",
    [string]$UcrtDir = "",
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
    Fail "64-bit Windows build host is required"
}
if (-not [Environment]::Is64BitProcess) {
    Fail "run a 64-bit PowerShell process"
}

$RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..\..")).Path
$LegacyDir = Join-Path $RepoRoot "legacy-win7"
$ProjectFile = Join-Path $LegacyDir "lanchat-win7.pro"
$NsiFile = Join-Path $LegacyDir "packaging\windows\lanchat-win7.nsi"
Require-File $ProjectFile "Qt project"
Require-File $NsiFile "NSIS script"

if (-not $Version) {
    $Version = Read-ProVersion $ProjectFile
}
if ($Version -notmatch '^[0-9]+(\.[0-9]+){1,3}$') {
    Fail "invalid -Version '$Version'; expected numeric x.y or x.y.z"
}
$QuadVersion = ConvertTo-QuadVersion $Version

$projectText = Get-Content -LiteralPath $ProjectFile -Raw
if ($projectText -notmatch '_WIN32_WINNT=0x0601' -or $projectText -notmatch 'WINVER=0x0601') {
    Fail "legacy project no longer declares _WIN32_WINNT=0x0601 / WINVER=0x0601; refusing to build a non-Windows-7 target"
}

if (-not $OutputDir) {
    $OutputDir = Join-Path $RepoRoot "dist\windows7\client"
}
if (-not [IO.Path]::IsPathRooted($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot $OutputDir
}
$OutputDir = [IO.Path]::GetFullPath($OutputDir)
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$InstallerPath = Join-Path $OutputDir "LanChat-Setup-Windows7-x64.exe"

$QtRoot = Resolve-QtRoot $QtDir
$QMake = Join-Path $QtRoot "bin\qmake.exe"
$WinDeployQt = Join-Path $QtRoot "bin\windeployqt.exe"
Require-File $QMake "qmake"
Require-File $WinDeployQt "windeployqt"

$QtVersion = Get-QtVersion $QMake
$QtVersionValue = [version]$QtVersion
if ($QtVersionValue -lt [version]"5.15.2" -or $QtVersionValue -ge [version]"5.16.0") {
    Fail "Qt 5.15.x is required for the Windows 7 client; found $QtVersion. Use Qt 5.15.2 MSVC2019 x64 (official open-source build) or 5.15.19-lts-lgpl if licensed."
}
if ($QtVersion -ne "5.15.19") {
    Write-Warning "Qt $QtVersion is supported for the Win7 client; 5.15.19-lts-lgpl is recommended if your licence provides it."
}
$XSpec = Get-QtXSpec $QMake
if ($XSpec -notlike "win32-msvc*") {
    Fail "Qt must be an MSVC build (win32-msvc*); found QMAKE_XSPEC=$XSpec"
}
Require-PeMachine (Join-Path $QtRoot "bin\Qt5Core.dll") 0x8664 "x64"
Write-Step "Qt $QtVersion (MSVC2019 x64) at $QtRoot"

$requiredQtDlls = @(
    "Qt5Core.dll",
    "Qt5Gui.dll",
    "Qt5Widgets.dll",
    "Qt5Network.dll",
    "Qt5WebSockets.dll",
    "Qt5Concurrent.dll"
)
foreach ($dll in $requiredQtDlls) {
    Require-File (Join-Path $QtRoot "bin\$dll") "Qt module $dll"
}
Require-File (Join-Path $QtRoot "plugins\platforms\qwindows.dll") "Qt Windows platform plugin"

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $cl) {
    Fail "cl.exe not found. Use the 'x64 Native Tools Command Prompt for VS 2019' or initialise the v142 environment first."
}
$nmake = Get-Command nmake.exe -ErrorAction SilentlyContinue
if (-not $nmake) {
    Fail "nmake.exe not found. Initialise the MSVC 2019 x64 environment first."
}

$clText = (& cmd.exe /c "cl 2>&1" | Out-String)
$clMatch = [regex]::Match($clText, "19\.\d+\.\d+")
if (-not $clMatch.Success) {
    Fail "cannot determine the MSVC compiler version from: $clText"
}
$MsvcVersion = $clMatch.Value
if ($MsvcVersion -notmatch '^19\.2\d\.') {
    Fail "MSVC 2019 v142 (cl 19.2x) is required for the Windows 7 client; found $MsvcVersion"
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

$BuildDir = Join-Path ([IO.Path]::GetTempPath()) ("lanchat-win7-" + [guid]::NewGuid().ToString("N"))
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

    $exe = Get-ChildItem -LiteralPath $BuildDir -Filter "LanChatWin7.exe" -Recurse -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
    if (-not $exe) {
        Fail "LanChatWin7.exe was not produced under $BuildDir"
    }
    Require-PeMachine $exe.FullName 0x8664 "x64"
    Write-Step "Built $($exe.FullName)"

    New-Item -ItemType Directory -Force -Path $PayloadDir | Out-Null
    $payloadExe = Join-Path $PayloadDir "LanChatWin7.exe"
    Copy-Item -LiteralPath $exe.FullName -Destination $payloadExe -Force

    Write-Step "windeployqt (Qt $QtVersion)"
    & $WinDeployQt --release --compiler-runtime --no-translations --no-opengl-sw $payloadExe
    if ($LASTEXITCODE -ne 0) {
        Fail "windeployqt failed with exit code $LASTEXITCODE"
    }
    # QtConcurrent::run is template-only; windeployqt может не положить
    # Qt5Concurrent.dll, хотя модуль слинкован. Копируем явно.
    $concurrentDll = Join-Path $QtRoot "bin\Qt5Concurrent.dll"
    if (Test-Path -LiteralPath $concurrentDll -PathType Leaf) {
        Copy-Item -LiteralPath $concurrentDll -Destination $PayloadDir -Force
    }

    $requiredPayload = @(
        "LanChatWin7.exe",
        "Qt5Core.dll",
        "Qt5Gui.dll",
        "Qt5Widgets.dll",
        "Qt5Network.dll",
        "Qt5WebSockets.dll",
        "Qt5Concurrent.dll",
        "platforms\qwindows.dll"
    )
    foreach ($item in $requiredPayload) {
        Require-File (Join-Path $PayloadDir $item) "deployed payload file"
    }

    $debugDlls = Get-ChildItem -LiteralPath $PayloadDir -Filter "Qt5*d.dll" -File -ErrorAction SilentlyContinue
    if ($debugDlls) {
        Fail ("debug Qt DLLs found in payload: {0}" -f (($debugDlls | ForEach-Object { $_.Name }) -join ", "))
    }

    $unwanted = Get-ChildItem -LiteralPath $PayloadDir -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match "^Qt5(WebEngine|Qml|Quick)" }
    if ($unwanted) {
        Write-Warning ("unexpected Qt modules in payload: {0}" -f (($unwanted | ForEach-Object { $_.Name }) -join ", "))
    }

    # OpenSSL must match the Qt build. Search an explicit directory first, then
    # the Qt bin directory; never use system DLLs from the build host.
    $openSslDirs = New-Object System.Collections.Generic.List[string]
    if ($OpenSslDir) {
        Require-Directory $OpenSslDir "OpenSSL directory"
        $openSslDirs.Add((Resolve-Path -LiteralPath $OpenSslDir).Path)
    }
    else {
        $openSslDirs.Add((Join-Path $QtRoot "bin"))
    }

    $sslFile = $null
    $cryptoFile = $null
    foreach ($dir in $openSslDirs) {
        if (-not $sslFile) {
            $sslFile = Get-ChildItem -LiteralPath $dir -Filter "libssl*.dll" -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -notmatch "d\.dll$" } |
                Select-Object -First 1
        }
        if (-not $cryptoFile) {
            $cryptoFile = Get-ChildItem -LiteralPath $dir -Filter "libcrypto*.dll" -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -notmatch "d\.dll$" } |
                Select-Object -First 1
        }
        if ($sslFile -and $cryptoFile) {
            break
        }
    }
    if (-not $sslFile -or -not $cryptoFile) {
        Fail "libssl*.dll and libcrypto*.dll not found. Pass -OpenSslDir with OpenSSL 1.1.1 x64 DLLs compatible with your Qt 5.15.x build."
    }
    Require-PeMachine $sslFile.FullName 0x8664 "x64"
    Require-PeMachine $cryptoFile.FullName 0x8664 "x64"
    Copy-Item -LiteralPath $sslFile.FullName -Destination (Join-Path $PayloadDir $sslFile.Name) -Force
    Copy-Item -LiteralPath $cryptoFile.FullName -Destination (Join-Path $PayloadDir $cryptoFile.Name) -Force
    Write-Step "OpenSSL: $($sslFile.Name), $($cryptoFile.Name)"

    # Prefer app-local MSVC/UCRT for a fully per-user install. Missing app-local
    # CRT is a warning because KB2999226/VC++ Redistributable is the documented
    # alternative, but it must be handled deliberately before release.
    $runtimeCopied = New-Object System.Collections.Generic.List[string]
    $runtimeSource = ""
    if ($MsvcRuntimeDir) {
        Require-Directory $MsvcRuntimeDir "MSVC runtime directory"
        $runtimeSource = (Resolve-Path -LiteralPath $MsvcRuntimeDir).Path
    }
    else {
        # VCToolsRedistDir may point at the v143 redist even when the v142
        # toolset is selected. Search all installed redist versions for the
        # VS2019 CRT first, so the Win7 payload does not silently depend on
        # the target machine's VC++ Redistributable.
        $runtimeCandidates = New-Object System.Collections.Generic.List[string]
        if ($env:VCToolsRedistDir) {
            $runtimeCandidates.Add((Join-Path $env:VCToolsRedistDir "x64\Microsoft.VC142.CRT"))
            $redistRoot = Split-Path -Parent $env:VCToolsRedistDir
            if (Test-Path -LiteralPath $redistRoot -PathType Container) {
                Get-ChildItem -LiteralPath $redistRoot -Directory -ErrorAction SilentlyContinue |
                    Sort-Object Name -Descending |
                    ForEach-Object {
                        $runtimeCandidates.Add((Join-Path $_.FullName "x64\Microsoft.VC142.CRT"))
                    }
            }
        }
        foreach ($candidate in $runtimeCandidates) {
            if (Test-Path -LiteralPath $candidate -PathType Container) {
                $runtimeSource = $candidate
                break
            }
        }
    }

    if ($runtimeSource) {
        $runtimeFiles = Get-ChildItem -LiteralPath $runtimeSource -Filter "*.dll" -File -ErrorAction SilentlyContinue
        foreach ($file in $runtimeFiles) {
            Require-PeMachine $file.FullName 0x8664 "x64"
            Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $PayloadDir $file.Name) -Force
            $runtimeCopied.Add($file.Name)
        }
    }

    foreach ($dll in @("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll")) {
        $target = Join-Path $PayloadDir $dll
        if (Test-Path -LiteralPath $target -PathType Leaf) {
            continue
        }
        $systemCopy = Join-Path $env:SystemRoot "System32\$dll"
        if (Test-Path -LiteralPath $systemCopy -PathType Leaf) {
            Copy-Item -LiteralPath $systemCopy -Destination $target -Force
            $runtimeCopied.Add($dll)
        }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $PayloadDir "vcruntime140.dll") -PathType Leaf)) {
        Write-Warning "app-local vcruntime140.dll is missing; Windows 7 target must have KB2999226 and VC++ 2015-2019 Redistributable (x64), or rebuild with app-local CRT"
    }

    $ucrtCopied = 0
    $ucrtSource = ""
    if ($UcrtDir) {
        Require-Directory $UcrtDir "UCRT directory"
        $ucrtSource = (Resolve-Path -LiteralPath $UcrtDir).Path
    }
    else {
        $ucrtCandidates = New-Object System.Collections.Generic.List[string]
        if ($env:WindowsSdkDir) {
            $ucrtCandidates.Add((Join-Path $env:WindowsSdkDir "Redist\ucrt\DLLs\x64"))
        }
        if (${env:ProgramFiles(x86)}) {
            $ucrtCandidates.Add((Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\Redist\ucrt\DLLs\x64"))
        }
        foreach ($candidate in $ucrtCandidates) {
            if (Test-Path -LiteralPath $candidate -PathType Container) {
                $ucrtSource = $candidate
                break
            }
        }
    }

    if ($ucrtSource) {
        $ucrtFiles = Get-ChildItem -LiteralPath $ucrtSource -Filter "*.dll" -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -eq "ucrtbase.dll" -or $_.Name -like "api-ms-win-crt-*.dll" }
        foreach ($file in $ucrtFiles) {
            Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $PayloadDir $file.Name) -Force
            $ucrtCopied++
        }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $PayloadDir "ucrtbase.dll") -PathType Leaf)) {
        Write-Warning "app-local UCRT is missing; Windows 7 target must have KB2999226 or a complete app-local UCRT payload"
    }

    $stylePlugin = Join-Path $PayloadDir "styles\qwindowsvistastyle.dll"
    if (-not (Test-Path -LiteralPath $stylePlugin -PathType Leaf)) {
        Write-Host "note: styles\qwindowsvistastyle.dll is absent; Qt will use the default style"
    }

    if ($Sign) {
        Invoke-CodeSign -SignTool $SignTool -FilePath $payloadExe -PfxPath $PfxPath -TimestampUrl $TimestampUrl
    }

    Write-Step "makensis"
    $makensisArgs = @(
        "/V2",
        "/DVERSION=$Version",
        "/DVERSION_QUAD=$QuadVersion",
        "/DARCH=x64",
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
    $appLocalRuntime = if ($runtimeCopied.Count -gt 0) { "yes" } else { "no" }

    $buildInfo = @(
        "product=lanchat-legacy-win7",
        "version=$Version",
        "target=windows7-sp1-x64",
        "installer=LanChat-Setup-Windows7-x64.exe",
        "installer_size_bytes=$((Get-Item -LiteralPath $InstallerPath).Length)",
        "installer_sha256=$installerHash",
        "payload_exe_sha256=$payloadHash",
        "qt_version=$QtVersion",
        "qt_dir=$QtRoot",
        "msvc_version=$MsvcVersion",
        "openssl_ssl=$($sslFile.Name)",
        "openssl_crypto=$($cryptoFile.Name)",
        "app_local_msvc_runtime=$appLocalRuntime",
        "app_local_ucrt_files=$ucrtCopied",
        "signed=$signedValue",
        "build_time_utc=$([DateTime]::UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ"))",
        "source_commit=$(Get-GitCommit $RepoRoot)",
        "source_root=$RepoRoot",
        "build_script=scripts/windows/build-windows7.ps1",
        "runtime_tested_on_windows=no",
        "minimum_windows=Windows 7 SP1 x64"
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
