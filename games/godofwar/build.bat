@echo off
rem Builds viewpoint-freecam for God of War into dist\godofwar\xinput1_4.dll (intermediate files: build\godofwar\).
rem Needs VS 2022 Build Tools. The export stubs are in proxies\xinput1_4\ (gen_stubs.py; committed).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
set "B=%~dp0..\..\build\godofwar"
set "D=%~dp0..\..\dist\godofwar"
set "P=%~dp0..\..\proxies\xinput1_4"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
call "%~dp0..\..\version.bat" "God of War" xinput1_4.dll || exit /b 1
ml64 /nologo /c /Fo stubs.obj "%P%\stubs.asm" || exit /b 1
cl /nologo /DFC_VERSION=%FC_VERSION% /O1 /std:c++17 /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" stubs.obj version.res /Fe:"%D%\xinput1_4.dll" /link /DEF:"%P%\exports.def" /IMPLIB:xinput1_4.lib kernel32.lib user32.lib gdi32.lib
