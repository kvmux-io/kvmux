# SPDX-License-Identifier: Apache-2.0
#
# Packs the Windows installer (kvmux.iss) from an x64 and an ARM64 build, on a build machine.
# Inno Setup is fetched by its hash, so what packs the installer is the program that was
# looked at. With -Sign, Inno Setup has simplysign.ps1 sign the uninstaller and the installer;
# SimplySign must be logged in then.
param(
    [Parameter(Mandatory = $true)][string]$X64Dir,
    [Parameter(Mandatory = $true)][string]$Arm64Dir,
    [Parameter(Mandatory = $true)][string]$OutputDir,
    [Parameter(Mandatory = $true)][string]$Version,
    [switch]$Sign
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$innoUrl = 'https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-6.7.4.exe'
$innoSha256 = 'a549929319f9120716677c685535ca4671e4b937b5fdc87e2585f32d8eb30e8c'
$temp = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [IO.Path]::GetTempPath() }
$inno = Join-Path $temp 'inno'

if (-not (Test-Path "$inno\ISCC.exe")) {
    Invoke-WebRequest $innoUrl -OutFile "$temp\innosetup.exe"
    $hash = (Get-FileHash "$temp\innosetup.exe" -Algorithm SHA256).Hash
    if ($hash -ne $innoSha256) { throw "Inno Setup's installer is not the expected file: $hash" }
    Start-Process "$temp\innosetup.exe" -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=$inno"
    if (-not (Test-Path "$inno\ISCC.exe")) { throw 'Inno Setup did not install' }
}

$x64 = (Resolve-Path -LiteralPath $X64Dir).Path
$arm64 = (Resolve-Path -LiteralPath $Arm64Dir).Path
foreach ($dir in $x64, $arm64) {
    if (-not (Test-Path "$dir\kvmux.exe")) { throw "No kvmux.exe in $dir" }
}
New-Item -ItemType Directory -Force $OutputDir | Out-Null
$out = (Resolve-Path -LiteralPath $OutputDir).Path

$arguments = @("/DAppVersion=$Version", "/DX64Dir=$x64", "/DArm64Dir=$arm64", "/DOutputDir=$out")
if ($Sign) {
    # Inno Setup puts the file's name in the place of $f, and a quotation mark in the place of $q.
    $signer = Join-Path $PSScriptRoot 'simplysign.ps1'
    $arguments += '/DSigned'
    $arguments += "/Skvmuxsign=pwsh -NoProfile -File `$q$signer`$q sign `$f"
}
& "$inno\ISCC.exe" @arguments (Join-Path $PSScriptRoot 'kvmux.iss')
if ($LASTEXITCODE) { throw "Inno Setup ended with $LASTEXITCODE" }
Get-ChildItem $out | Select-Object Name, Length
