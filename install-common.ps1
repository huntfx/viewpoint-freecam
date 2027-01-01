# Shared install logic, dot-sourced by each game's install.ps1.
#
# A camera is a stand-in for a Windows DLL the game imports (<Name>.dll), copied next to the game's exe. Nothing of the
# game's is renamed or replaced: "on" copies our DLL in, "off" deletes it. If another mod's <Name>.dll is already
# there, it is left alone; the player can rename it to <Name>.orig.dll and run "on" again, and the camera then passes
# every call on to it, so both run. Any other <Name>.<anything>.dll there is loaded by the camera as well. Our DLLs are recognised by the text "viewpoint-freecam" inside them.

$Orig = '.orig.dll'   # FC_ORIG_SUFFIX in fc_proxy.h

function Test-ViewpointFreecam([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($Path)).Contains('viewpoint-freecam')
}

# Mode       on | off | status
# Dir        the game's exe folder
# Name       stand-in DLL name without .dll (xinput1_3, dinput8, ...)
# Ours       the built DLL (dist\<game>\<Name>.dll)
# Processes  the game's process names (on / off refused while one runs)
function Invoke-ProxyInstall {
    param([string]$Mode, [string]$Dir, [string]$Name, [string]$Ours, [string[]]$Processes)
    $dll = Join-Path $Dir "$Name.dll"
    $orig = Join-Path $Dir "$Name$Orig"

    if ($Mode -ne 'status' -and (Get-Process -Name $Processes -ErrorAction SilentlyContinue)) {
        throw 'the game is running; close it first'
    }
    switch ($Mode) {
        'on' {
            if (-not (Test-Path -LiteralPath $Ours)) { throw "$Ours isn't built yet: run build.bat first" }
            if ((Test-Path -LiteralPath $dll) -and -not (Test-ViewpointFreecam $dll)) {
                throw ("another mod's $Name.dll is already in $Dir; left alone. To run both, rename it to " +
                       "$Name$Orig (viewpoint-freecam passes every call on to it) and run this again.")
            }
            Copy-Item -LiteralPath $Ours -Destination $dll -Force
        }
        'off' {
            if (Test-ViewpointFreecam $dll) { Remove-Item -LiteralPath $dll }
            if (Test-Path -LiteralPath $orig) { "$Name$Orig is still there: rename it back to $Name.dll if its mod should keep running" }
        }
    }

    if (-not (Test-Path -LiteralPath $dll)) { "viewpoint-freecam not installed (no $Name.dll in $Dir)" }
    elseif (-not (Test-ViewpointFreecam $dll)) { "viewpoint-freecam not installed ($Name.dll in $Dir is another mod's)" }
    else {
        $same = (Get-FileHash -LiteralPath $dll).Hash -eq (Get-FileHash -LiteralPath $Ours -ErrorAction SilentlyContinue).Hash
        $line = "viewpoint-freecam $((Get-Item -LiteralPath $dll).VersionInfo.ProductVersion) installed (" + $(if ($same) { 'same build as dist\' } else { 'a different build from the one in dist\' }) + ')'
        $line + $(if (Test-Path -LiteralPath $orig) { "; calls go on to $Name$Orig" } else { "; calls go on to Windows' $Name.dll" })
        $others = @(Get-ChildItem -LiteralPath $Dir -Filter "$Name.*.dll" | Where-Object { $_.Name -ne "$Name$Orig" -and $_.Name -ne "$Name.dll" })
        if ($others) { "also loaded: $($others.Name -join ', ')" }
    }
}
