@echo off
rem Builds viewpoint-freecam for Redout 1 and 2 into dist\redout\xinput1_3.dll (intermediate files: build\redout\).
rem Needs VS 2022 Build Tools. The export stubs are in proxies\xinput1_3\ (gen_stubs.py; committed).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
set "B=%~dp0..\..\build\redout"
set "D=%~dp0..\..\dist\redout"
set "P=%~dp0..\..\proxies\xinput1_3"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
call "%~dp0..\..\version.bat" "Redout 2 / Redout" xinput1_3.dll || exit /b 1
ml64 /nologo /c /Fo stubs.obj "%P%\stubs.asm" || exit /b 1
cl /nologo /DFC_VERSION=%FC_VERSION% /O1 /std:c++17 /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" stubs.obj version.res /Fe:"%D%\xinput1_3.dll" /link /DEF:"%P%\exports.def" /IMPLIB:xinput1_3.lib kernel32.lib user32.lib gdi32.lib
