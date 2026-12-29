@echo off
rem Builds viewpoint-freecam for No Man's Sky into dist\nomanssky\xinput9_1_0.dll (intermediate files: build\nomanssky\).
rem Needs VS 2022 Build Tools. The export stubs are in proxies\xinput9_1_0\ (gen_stubs.py; committed).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
set "B=%~dp0..\..\build\nomanssky"
set "D=%~dp0..\..\dist\nomanssky"
set "P=%~dp0..\..\proxies\xinput9_1_0"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
call "%~dp0..\..\version.bat" "No Man's Sky" xinput9_1_0.dll || exit /b 1
ml64 /nologo /c /Fo stubs.obj "%P%\stubs.asm" || exit /b 1
ml64 /nologo /c /Fo hook.obj "%~dp0hook.asm" || exit /b 1
cl /nologo /DFC_VERSION=%FC_VERSION% /O1 /std:c++17 /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" stubs.obj hook.obj version.res /Fe:"%D%\xinput9_1_0.dll" /link /DEF:"%P%\exports.def" /IMPLIB:xinput9_1_0.lib kernel32.lib user32.lib gdi32.lib
