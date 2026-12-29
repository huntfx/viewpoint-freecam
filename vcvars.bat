@echo off
rem Called by every build.bat: vcvars.bat 32|64
rem Finds Visual Studio 2022 or newer (any edition, Build Tools included) and sets up its 32-bit or 64-bit compiler.
set "FC_VS="
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -version 17.0 -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "FC_VS=%%i"
if not defined FC_VS (
    echo Visual Studio 2022 or newer with the C++ tools wasn't found. The free Build Tools are enough.
    exit /b 1
)
call "%FC_VS%\VC\Auxiliary\Build\vcvars%~1.bat" >nul
