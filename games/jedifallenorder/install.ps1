# Install / remove viewpoint-freecam for STAR WARS Jedi: Fallen Order: copies dist\jedifallenorder\xinput1_3.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\Jedi Fallen Order"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = Join-Path $GameDir 'SwGame\Binaries\Win64'
if (-not (Test-Path (Join-Path $dir 'SwGame-Win64-Shipping.exe'))) { throw "no SwGame-Win64-Shipping.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'xinput1_3' -Ours (Join-Path $PSScriptRoot '..\..\dist\jedifallenorder\xinput1_3.dll') -Processes 'starwarsjedifallenorder', 'SwGame-Win64-Shipping'
