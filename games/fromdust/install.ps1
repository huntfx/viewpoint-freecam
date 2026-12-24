# Install / remove viewpoint-freecam for From Dust: copies dist\fromdust\dinput8.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\From Dust"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = $GameDir
if (-not (Test-Path (Join-Path $dir 'From_Dust.exe'))) { throw "no From_Dust.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'dinput8' -Ours (Join-Path $PSScriptRoot '..\..\dist\fromdust\dinput8.dll') -Processes 'From_Dust'
