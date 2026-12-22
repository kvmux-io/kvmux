# SPDX-License-Identifier: Apache-2.0
#
# Checks an installer on a build machine: it must install, the installed program must run, and
# the uninstaller must leave nothing of the program behind.
param([Parameter(Mandatory = $true)][string]$Setup)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$temp = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [IO.Path]::GetTempPath() }
$setupFile = (Resolve-Path -LiteralPath $Setup).Path
$where = Join-Path $temp 'installed'
$p = Start-Process $setupFile -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=$where", "/LOG=$temp\install.log"
if ($p.ExitCode) { Get-Content "$temp\install.log" -Tail 40; throw "Setup ended with $($p.ExitCode)" }
& "$where\kvmux-cli.exe" devices
if ($LASTEXITCODE) { throw 'The installed kvmux-cli does not run' }
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
if (($path -split ';') -notcontains $where) { throw "Setup did not add $where to the Path: $path" }
$p = Start-Process "$where\unins000.exe" -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
if ($p.ExitCode) { throw "The uninstaller ended with $($p.ExitCode)" }
Start-Sleep 3 # the uninstaller's last step, removing itself, runs after it returns
if (Test-Path "$where\kvmux.exe") { throw 'The uninstaller left the program behind' }
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
if (($path -split ';') -contains $where) { throw "The uninstaller left $where on the Path" }
Write-Host 'The installer installs, the program runs, and the uninstaller removes it.'
