# Builds the UI and the host. Usage: .\build.ps1 [-Run] [-Setup]
# -Setup also makes build\Release\RE-WTF-setup.exe, the one file to give to others.
param([switch]$Run, [switch]$Setup)
$ErrorActionPreference = 'Stop'

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed with exit code $LASTEXITCODE" }
}

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    # Not on PATH: use the copy that ships with Visual Studio.
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
}

if (-not (Test-Path "$PSScriptRoot\ui\node_modules")) {
    Invoke-Checked 'npm.cmd' @('--prefix', "$PSScriptRoot\ui", 'ci')
}
Invoke-Checked 'npm.cmd' @('--prefix', "$PSScriptRoot\ui", 'run', 'build')
Invoke-Checked $cmake @('-S', $PSScriptRoot, '-B', "$PSScriptRoot\build", '-A', 'x64')
Invoke-Checked $cmake @('--build', "$PSScriptRoot\build", '--config', 'Release')
if ($Setup) { Invoke-Checked $cmake @('--build', "$PSScriptRoot\build", '--config', 'Release', '--target', 'setup') }

if ($Run) { & "$PSScriptRoot\build\Release\rewtf.exe" }
