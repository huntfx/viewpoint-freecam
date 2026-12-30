@echo off
rem Builds viewpoint-freecam for Severed Steel into dist\severedsteel\dsound.dll (intermediate files: build\severedsteel\).
rem Needs VS 2022 Build Tools or newer. The export stubs are in proxies\dsound\ (gen_stubs.py; committed).
call "%~dp0..\..\vcvars.bat" 64 || exit /b 1
set "B=%~dp0..\..\build\severedsteel"
set "D=%~dp0..\..\dist\severedsteel"
set "P=%~dp0..\..\proxies\dsound"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
call "%~dp0..\..\version.bat" "Severed Steel" dsound.dll || exit /b 1
ml64 /nologo /c /Fo stubs.obj "%P%\stubs.asm" || exit /b 1
cl /nologo /DFC_VERSION=%FC_VERSION% /O1 /std:c++17 /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" stubs.obj version.res /Fe:"%D%\dsound.dll" /link /DEF:"%P%\exports.def" /IMPLIB:dsound.lib kernel32.lib user32.lib gdi32.lib
