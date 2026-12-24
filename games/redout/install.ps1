# Install / remove viewpoint-freecam for Redout 2 or Redout: copies dist\redout\xinput1_3.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\Redout2"
# Redout 2 and Redout 1 use the same DLL: run it once for each game's folder.
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = @('Redout2\Binaries\Win64', 'redout\Binaries\Win64') | ForEach-Object { Join-Path $GameDir $_ } |
    Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $dir) { $dir = Join-Path $GameDir 'redout\Binaries\Win64' }
if (-not (Test-Path (Join-Path $dir '*-Win64-Shipping.exe'))) { throw "no *-Win64-Shipping.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput1_3' -Ours (Join-Path $PSScriptRoot '..\..\dist\redout\xinput1_3.dll') -Processes 'Redout2-Win64-Shipping', 'redout-Win64-Shipping'
