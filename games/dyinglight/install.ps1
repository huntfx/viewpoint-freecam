# Install / remove viewpoint-freecam for Dying Light (2015): copies dist\dyinglight\xinput1_3.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\Dying Light"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = $GameDir
if (-not (Test-Path (Join-Path $dir 'DyingLightGame.exe'))) { throw "no DyingLightGame.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput1_3' -Ours (Join-Path $PSScriptRoot '..\..\dist\dyinglight\xinput1_3.dll') -Processes 'DyingLightGame'
