@echo off
rem Called by every build.bat, from its build folder: version.bat "<game's name>" <dll>
rem Checks the release version and makes version.res, which the DLL's Properties > Details page shows.
rem
rem The version is the release date in the FC_VERSION environment variable: 2026.12.29, or 2026.12.29.1 for a second
rem release that day. Without it the build is marked "dev".
if not defined FC_VERSION set "FC_VERSION=dev"
set "FC_NUMBERS=0,0,0,0"
if "%FC_VERSION%"=="dev" goto write
echo(%FC_VERSION%| findstr /r /x /c:"20[0-9][0-9]\.[1-9][0-9]*\.[1-9][0-9]*" /c:"20[0-9][0-9]\.[1-9][0-9]*\.[1-9][0-9]*\.[1-9][0-9]*" >nul
if errorlevel 1 (
    echo FC_VERSION is "%FC_VERSION%": it has to be a date such as 2026.12.29, without leading zeros
    exit /b 1
)
set "FC_NUMBERS=%FC_VERSION:.=,%"
for /f "tokens=4 delims=," %%n in ("%FC_NUMBERS%") do goto write
set "FC_NUMBERS=%FC_NUMBERS%,0"
:write
> version.rc (
    echo 1 VERSIONINFO FILEVERSION %FC_NUMBERS% PRODUCTVERSION %FC_NUMBERS% FILEOS 0x40004L FILETYPE 0x2L
    echo BEGIN
    echo   BLOCK "StringFileInfo" BEGIN BLOCK "040904b0" BEGIN
    echo     VALUE "ProductName", "Viewpoint Freecam"
    echo     VALUE "FileDescription", "Viewpoint Freecam - %~1"
    echo     VALUE "ProductVersion", "%FC_VERSION%"
    echo     VALUE "FileVersion", "%FC_VERSION%"
    echo     VALUE "OriginalFilename", "%~2"
    echo   END END
    echo   BLOCK "VarFileInfo" BEGIN VALUE "Translation", 0x409, 1200 END
    echo END
)
rc /nologo /fo version.res version.rc
