# Install / remove viewpoint-freecam for Cyberpunk 2077: copies dist\cyberpunk2077\xinput9_1_0.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\Cyberpunk 2077"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = Join-Path $GameDir 'bin\x64'
if (-not (Test-Path (Join-Path $dir 'Cyberpunk2077.exe'))) { throw "no Cyberpunk2077.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput9_1_0' -Ours (Join-Path $PSScriptRoot '..\..\dist\cyberpunk2077\xinput9_1_0.dll') -Processes 'Cyberpunk2077'
