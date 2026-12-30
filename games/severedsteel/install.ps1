# Install / remove viewpoint-freecam for Severed Steel: copies dist\severedsteel\dsound.dll (made by build.bat) next to the game's exe.
#   powershell -File install.ps1 on|off|status "<game's install folder>"
#   e.g. install.ps1 on "C:\Program Files (x86)\Steam\steamapps\common\SeveredSteel"
# Nothing of the game's is renamed or replaced; "off" deletes our DLL. Settings: %APPDATA%\viewpoint-freecam\ (created on
# first run); log: %LOCALAPPDATA%\viewpoint-freecam\logs\.
param(
    [Parameter(Mandatory)][ValidateSet('on', 'off', 'status')][string]$Mode,
    [Parameter(Mandatory)][string]$GameDir
)
. (Join-Path $PSScriptRoot '..\..\install-common.ps1')
$dir = Join-Path $GameDir 'ThankYouVeryCool\Binaries\Win64'
if (-not (Test-Path (Join-Path $dir 'ThankYouVeryCool-Win64-Shipping.exe'))) { throw "no ThankYouVeryCool-Win64-Shipping.exe in '$dir': is '$GameDir' the game's install folder?" }
Invoke-ProxyInstall -Mode $Mode -Dir $dir -Name 'dsound' -Ours (Join-Path $PSScriptRoot '..\..\dist\severedsteel\dsound.dll') -Processes 'ThankYouVeryCool-Win64-Shipping'
