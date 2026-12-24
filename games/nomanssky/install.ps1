# Install / remove viewpoint-freecam for No Man's Sky: copies dist\nomanssky\xinput9_1_0.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\No Man's Sky"
# Play offline.
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = Join-Path $GameDir 'Binaries'
if (-not (Test-Path (Join-Path $dir 'NMS.exe'))) { throw "no NMS.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput9_1_0' -Ours (Join-Path $PSScriptRoot '..\..\dist\nomanssky\xinput9_1_0.dll') -Processes 'NMS'
