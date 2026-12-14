# Install ardour-stems from this unpacked release, for the current user.
#
#   install.cmd                 (or: powershell -ExecutionPolicy Bypass -File install.ps1)
#   install.cmd -Uninstall      remove what this put there
#
# Installs to %LOCALAPPDATA%\ardour-stems and puts the script in Ardour 9's
# script folder (%LOCALAPPDATA%\Ardour9\scripts). No administrator rights.

param([switch]$Uninstall)
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Join-Path $env:LOCALAPPDATA 'ardour-stems'
$config = if ($env:XDG_CONFIG_HOME) { $env:XDG_CONFIG_HOME } else { $env:LOCALAPPDATA }
$scripts = Join-Path $config 'Ardour9\scripts'
$share = Join-Path $root 'share\ardour-stems'

if ($Uninstall) {
    foreach ($d in 'bin', 'share\doc') {
        Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $root $d)
    }
    # Keep downloaded weights unless asked: they are 84 MB to fetch again.
    Get-ChildItem -ErrorAction SilentlyContinue $share | Where-Object { $_.Extension -ne '.safetensors' } |
        Remove-Item -Force
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $scripts 'ardour_stems.lua')
    Write-Host "Removed ardour-stems from $root and $scripts."
    if (Get-ChildItem -ErrorAction SilentlyContinue "$share\*.safetensors") {
        Write-Host "The downloaded model weights are still in $share; delete that folder too if you do not want them."
    }
    Write-Host 'In Ardour, remove Separate Stems in Edit > Lua Scripts > Script Manager.'
    exit 0
}

# ONNX Runtime needs Microsoft's Visual C++ runtime, which most systems have.
$vc = Get-ItemProperty -ErrorAction SilentlyContinue 'HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64'
if (-not $vc -or $vc.Installed -ne 1) {
    Write-Host 'ardour-stems needs the Microsoft Visual C++ Redistributable (x64), which is not installed.'
    Write-Host 'Get it from Microsoft: https://aka.ms/vs/17/release/vc_redist.x64.exe'
    Write-Host 'Then run install.cmd again.'
    exit 1
}

New-Item -ItemType Directory -Force $root, $scripts | Out-Null
Copy-Item -Recurse -Force (Join-Path $here 'bin'), (Join-Path $here 'share') $root
Copy-Item -Force (Join-Path $here 'share\ardour-stems\ardour_stems.lua') $scripts
# Files from a downloaded zip carry a "came from the internet" mark.
Get-ChildItem -Recurse $root | Unblock-File

& (Join-Path $root 'bin\ardour-stems.exe') --help | Out-Null
if ($LASTEXITCODE -ne 0) {
    Write-Host "Installed, but ardour-stems.exe does not start (exit code $LASTEXITCODE)."
    exit 1
}

Write-Host @"
Installed ardour-stems to $root and the Ardour script to $scripts.

Next, in Ardour:
  1. Edit > Lua Scripts > Script Manager
  2. Select an empty slot under Action Scripts, press Add/Set, choose Separate Stems.
  3. Select audio regions and run Edit > Lua Scripts > Separate Stems.

Updating from an earlier version? Remove Separate Stems in the Script Manager
and add it again: Ardour keeps its own compiled copy of the script.
"@
