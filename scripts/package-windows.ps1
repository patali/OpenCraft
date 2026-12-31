# Make the installer of OpenCraft for Windows. Run it on Windows, in PowerShell.
#
# Usage: scripts\package-windows.ps1 [-SkipBuild] [-OutDir <directory>]
#
#   -SkipBuild   Do not build: use <OutDir>\stage\opencraft.exe as it is.
#   -OutDir      The directory for the output. The default is target\windows.
#
# The script needs:
#   - Blood, the version that workspace.blood pins (docs/WINDOWS.md tells how to install it)
#   - Clang with lld-link, and the Visual Studio Build Tools with a Windows SDK
#   - NSIS 3 (makensis.exe), on PATH or in its usual directory
#
# The output:
#   <OutDir>\stage\                                     the files that the installer contains
#   <OutDir>\OpenCraft-<version>-windows-x64-setup.exe  the installer
#   <OutDir>\OpenCraft-<version>-windows-x64-setup.exe.sha256
#
# The installer has no signature: Windows SmartScreen shows a warning for it.

param(
    [switch]$SkipBuild,
    [string]$OutDir = "target\windows"
)

$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")

function Fail([string]$Text) {
    Write-Error "package-windows.ps1: $Text"
    exit 1
}

if (-not (Test-Path "pkg\app\main.blood")) { Fail "this is not a checkout of OpenCraft." }

$match = Select-String -Path "pkg\app\main.blood" -Pattern '^pub const APP_VERSION: str = "(.*)"$'
if (-not $match) { Fail "pkg\app\main.blood has no APP_VERSION." }
$version = $match.Matches[0].Groups[1].Value

$out = New-Item -ItemType Directory -Force -Path $OutDir
$stage = Join-Path $out.FullName "stage"
$exe = Join-Path $stage "opencraft.exe"

if (-not $SkipBuild) {
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    Write-Host "== Build OpenCraft $version"
    & blood pkg fetch
    if ($LASTEXITCODE -ne 0) { Fail "blood pkg fetch failed." }
    & blood build pkg/app --release -o $exe
    if ($LASTEXITCODE -ne 0) { Fail "blood build failed." }
}
if (-not (Test-Path $exe)) { Fail "$exe is not there." }

Write-Host "== Copy the files"
Copy-Item "pkg\app\windows\OpenCraft.ico" (Join-Path $stage "OpenCraft.ico") -Force
Copy-Item "LICENSE" (Join-Path $stage "LICENSE.txt") -Force
Copy-Item "THIRD-PARTY-NOTICES.txt" (Join-Path $stage "THIRD-PARTY-NOTICES.txt") -Force

$assets = Join-Path $stage "assets"
if (Test-Path $assets) { Remove-Item -Recurse -Force $assets }
New-Item -ItemType Directory -Force -Path $assets | Out-Null
foreach ($name in @("lucide.tsv", "lucide-LICENSE", "opencraft-icons.tsv")) {
    Copy-Item (Join-Path "assets" $name) (Join-Path $assets $name)
}
# assets\skill.md is a link in the repository. A checkout on Windows has no links, thus the
# file comes from its source.
Copy-Item "skills\opencraft\SKILL.md" (Join-Path $assets "skill.md")
Copy-Item -Recurse "assets\starters" (Join-Path $assets "starters")
Copy-Item -Recurse "assets\ready" (Join-Path $assets "ready")

$makensis = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
if (-not $makensis) {
    foreach ($dir in @(${env:ProgramFiles(x86)}, $env:ProgramFiles)) {
        if ($dir -and (Test-Path (Join-Path $dir "NSIS\makensis.exe"))) {
            $makensis = Join-Path $dir "NSIS\makensis.exe"
            break
        }
    }
}
if (-not $makensis) { Fail "makensis.exe is not on PATH and not in the NSIS directory. Install NSIS 3." }

$installer = Join-Path $out.FullName "OpenCraft-$version-windows-x64-setup.exe"
Write-Host "== Make $installer"
& $makensis /V2 "/DVERSION=$version" "/DSTAGE=$stage" "/DOUTFILE=$installer" "packaging\windows\opencraft.nsi"
if ($LASTEXITCODE -ne 0) { Fail "makensis failed." }

$hash = (Get-FileHash -Algorithm SHA256 $installer).Hash.ToLower()
$leaf = Split-Path -Leaf $installer
Set-Content -Path "$installer.sha256" -Value "$hash  $leaf" -Encoding ascii
Write-Host "$hash  $leaf"
