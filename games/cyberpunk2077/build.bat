@echo off
rem Builds viewpoint-freecam for Cyberpunk 2077 into dist\cyberpunk2077\xinput9_1_0.dll (intermediate files: build\cyberpunk2077\).
rem Needs VS 2022 Build Tools or newer. The export stubs are in proxies\xinput9_1_0\ (gen_stubs.py; committed).
call "%~dp0..\..\vcvars.bat" 64 || exit /b 1
set "B=%~dp0..\..\build\cyberpunk2077"
set "D=%~dp0..\..\dist\cyberpunk2077"
set "P=%~dp0..\..\proxies\xinput9_1_0"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
call "%~dp0..\..\version.bat" "Cyberpunk 2077" xinput9_1_0.dll || exit /b 1
ml64 /nologo /c /Fo stubs.obj "%P%\stubs.asm" || exit /b 1
cl /nologo /DFC_VERSION=%FC_VERSION% /O1 /std:c++17 /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" stubs.obj version.res /Fe:"%D%\xinput9_1_0.dll" /link /DEF:"%P%\exports.def" /IMPLIB:xinput9_1_0.lib kernel32.lib user32.lib gdi32.lib
