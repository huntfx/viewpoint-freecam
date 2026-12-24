# Install / remove viewpoint-freecam for God of War (2018): copies dist\godofwar\xinput1_4.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\GodOfWar"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = $GameDir
if (-not (Test-Path (Join-Path $dir 'GoW.exe'))) { throw "no GoW.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput1_4' -Ours (Join-Path $PSScriptRoot '..\..\dist\godofwar\xinput1_4.dll') -Processes 'GoW'
