# Shared helpers for the LanChat Windows build scripts.
# ASCII only: Windows PowerShell 5.1 reads UTF-8 scripts without a BOM as ANSI.
# Keep this file compatible with Windows PowerShell 5.1 and PowerShell 7.

Set-StrictMode -Version Latest

function Fail {
    param([Parameter(Mandatory = $true)][string]$Message)
    throw $Message
}

function Write-Step {
    param([Parameter(Mandatory = $true)][string]$Message)
    Write-Host ""
    Write-Host "==> $Message" -ForegroundColor Cyan
}

function Require-File {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Description
    )
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        Fail "$Description not found: $Path"
    }
}

function Require-Directory {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Description
    )
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        Fail "$Description not found: $Path"
    }
}

function Resolve-QtRoot {
    param([string]$QtDir = "")

    $candidates = New-Object System.Collections.Generic.List[string]
    if ($QtDir) {
        $full = [IO.Path]::GetFullPath($QtDir)
        $candidates.Add($full)
        $parent = Split-Path -Parent $full
        if ($parent) {
            $candidates.Add($parent)
        }
    }

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate "bin\qmake.exe") -PathType Leaf) {
            return $candidate
        }
        if (Test-Path -LiteralPath (Join-Path $candidate "qmake.exe") -PathType Leaf) {
            return (Split-Path -Parent $candidate)
        }
    }

    if ($QtDir) {
        Fail "qmake.exe not found under -QtDir '$QtDir'. Pass the Qt prefix (for example C:\Qt\6.8.3\msvc2022_64) or its bin directory."
    }

    $command = Get-Command qmake.exe -ErrorAction SilentlyContinue
    if (-not $command) {
        $command = Get-Command qmake -ErrorAction SilentlyContinue
    }
    if (-not $command) {
        Fail "qmake.exe not found. Pass -QtDir <Qt prefix>, for example C:\Qt\6.8.3\msvc2022_64, or run in a shell with Qt in PATH."
    }

    $bin = Split-Path -Parent $command.Source
    return (Split-Path -Parent $bin)
}

function Get-QtVersion {
    param([Parameter(Mandatory = $true)][string]$QMake)

    $raw = & $QMake -query QT_VERSION 2>&1
    if ($LASTEXITCODE -ne 0) {
        Fail "qmake -query QT_VERSION failed: $raw"
    }
    $text = ($raw | Out-String).Trim()
    $match = [regex]::Match($text, "\b\d+\.\d+(?:\.\d+)?\b")
    if (-not $match.Success) {
        Fail "cannot parse Qt version from: $text"
    }
    return $match.Value
}

function Get-QtXSpec {
    param([Parameter(Mandatory = $true)][string]$QMake)

    $raw = & $QMake -query QMAKE_XSPEC 2>&1
    if ($LASTEXITCODE -ne 0) {
        Fail "qmake -query QMAKE_XSPEC failed: $raw"
    }
    return (($raw | Out-String).Trim())
}

function Read-ProVersion {
    param([Parameter(Mandatory = $true)][string]$ProFile)

    Require-File $ProFile "Qt project file"
    $match = Select-String -LiteralPath $ProFile -Pattern '^\s*VERSION\s*=\s*([0-9]+(?:\.[0-9]+){1,3})\s*$' |
        Select-Object -First 1
    if (-not $match) {
        Fail "VERSION = x.y.z not found in $ProFile"
    }
    return $match.Matches[0].Groups[1].Value
}

function ConvertTo-QuadVersion {
    param([Parameter(Mandatory = $true)][string]$Version)

    $parts = $Version.Split(".")
    while ($parts.Length -lt 4) {
        $parts += "0"
    }
    if ($parts.Length -gt 4) {
        Fail "version must have at most four numeric components: $Version"
    }
    foreach ($part in $parts) {
        $number = 0
        if (-not [int]::TryParse($part, [ref]$number) -or $number -lt 0 -or $number -gt 65535) {
            Fail "invalid VERSION component '$part' in $Version"
        }
    }
    return ($parts -join ".")
}

function Get-PeMachine {
    param([Parameter(Mandatory = $true)][string]$Path)

    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        $reader = New-Object System.IO.BinaryReader($stream)
        if ($stream.Length -lt 0x40) {
            return 0
        }
        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        if ($peOffset -lt 0 -or $peOffset -gt ($stream.Length - 6)) {
            return 0
        }
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) {
            return 0
        }
        return [int]$reader.ReadUInt16()
    }
    finally {
        $stream.Dispose()
    }
}

function Require-PeMachine {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][int]$Expected,
        [Parameter(Mandatory = $true)][string]$ExpectedName
    )

    $actual = Get-PeMachine $Path
    if ($actual -ne $Expected) {
        Fail ("{0} has PE machine 0x{1:X4}, expected {2} (0x{3:X4})" -f $Path, $actual, $ExpectedName, $Expected)
    }
}

function Find-Nsis {
    $command = Get-Command makensis.exe -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    $roots = New-Object System.Collections.Generic.List[string]
    if (${env:ProgramFiles(x86)}) {
        $roots.Add(${env:ProgramFiles(x86)})
    }
    if ($env:ProgramFiles) {
        $roots.Add($env:ProgramFiles)
    }
    if ($env:LOCALAPPDATA) {
        $roots.Add((Join-Path $env:LOCALAPPDATA "Programs"))
    }

    foreach ($root in $roots) {
        $candidate = Join-Path $root "NSIS\makensis.exe"
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return $candidate
        }
    }

    Fail "makensis.exe not found. Install NSIS 3.x or add it to PATH."
}

function Find-SignTool {
    param([string]$SignTool = "")

    if ($SignTool) {
        Require-File $SignTool "signtool.exe"
        return $SignTool
    }

    $command = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    $roots = New-Object System.Collections.Generic.List[string]
    if (${env:ProgramFiles(x86)}) {
        $roots.Add(${env:ProgramFiles(x86)})
    }
    if ($env:ProgramFiles) {
        $roots.Add($env:ProgramFiles)
    }

    foreach ($root in $roots) {
        $pattern = Join-Path $root "Windows Kits\10\bin\*\x64\signtool.exe"
        $found = Get-ChildItem -Path $pattern -File -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if ($found) {
            return $found.FullName
        }
    }

    Fail "signtool.exe not found. Install the Windows SDK or pass -SignTool <path>."
}

function Invoke-CodeSign {
    param(
        [Parameter(Mandatory = $true)][string]$SignTool,
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)][string]$PfxPath,
        [Parameter(Mandatory = $true)][string]$TimestampUrl
    )

    Require-File $FilePath "file to sign"
    Require-File $PfxPath "PFX certificate"
    if (-not $TimestampUrl) {
        Fail "-TimestampUrl (or LANCHAT_SIGN_TIMESTAMP_URL) is required with -Sign"
    }
    if (-not $env:LANCHAT_SIGN_PFX_PASSWORD) {
        Fail "LANCHAT_SIGN_PFX_PASSWORD is required with -Sign"
    }

    Write-Step "Signing $([IO.Path]::GetFileName($FilePath)) (SHA-256 + RFC3161)"
    $signArgs = @(
        "sign", "/fd", "SHA256", "/td", "SHA256",
        "/tr", $TimestampUrl,
        "/f", $PfxPath,
        "/p", $env:LANCHAT_SIGN_PFX_PASSWORD,
        $FilePath
    )
    & $SignTool @signArgs
    if ($LASTEXITCODE -ne 0) {
        Fail "signtool sign failed for $FilePath"
    }

    & $SignTool verify /pa /all /v $FilePath
    if ($LASTEXITCODE -ne 0) {
        Fail "signtool verify failed for $FilePath"
    }
}

function Get-Sha256 {
    param([Parameter(Mandatory = $true)][string]$Path)

    Require-File $Path "file to hash"
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Write-Checksums {
    param(
        [Parameter(Mandatory = $true)][string]$Directory,
        [Parameter(Mandatory = $true)][string[]]$Files
    )

    $lines = New-Object System.Collections.Generic.List[string]
    foreach ($file in $Files) {
        Require-File $file "file to hash"
        $hash = Get-Sha256 $file
        $name = [IO.Path]::GetFileName($file)
        $lines.Add("$hash  $name")
    }
    $encoding = New-Object System.Text.UTF8Encoding($false)
    [IO.File]::WriteAllText(
        (Join-Path $Directory "SHA256SUMS.txt"),
        (($lines.ToArray() -join "`n") + "`n"),
        $encoding
    )
}

function Write-Utf8Lines {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string[]]$Lines
    )

    $encoding = New-Object System.Text.UTF8Encoding($false)
    [IO.File]::WriteAllText($Path, (($Lines -join "`r`n") + "`r`n"), $encoding)
}

function Get-GitCommit {
    param([Parameter(Mandatory = $true)][string]$RepositoryRoot)

    $git = Get-Command git -ErrorAction SilentlyContinue
    if (-not $git) {
        return "unknown"
    }
    try {
        $value = & $git.Source -C $RepositoryRoot rev-parse HEAD 2>$null
        if ($LASTEXITCODE -eq 0 -and $value) {
            return ($value | Out-String).Trim()
        }
    }
    catch {
        return "unknown"
    }
    return "unknown"
}
