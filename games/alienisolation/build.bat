@echo off
rem Builds viewpoint-freecam for Alien: Isolation into dist\alienisolation\xinput1_3.dll (32-bit; intermediate files:
rem build\alienisolation\). Needs VS 2022 Build Tools (x86 tools).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
set "R=%~dp0..\.."
set "B=%R%\build\alienisolation"
set "D=%R%\dist\alienisolation"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
ml /nologo /c /safeseh /Fo stubs.obj "%R%\proxies\xinput1_3_x86\stubs.asm" || exit /b 1
cl /nologo /O1 /std:c++17 /EHa /LD /MT /I "%R%" "%~dp0freecam.cpp" stubs.obj /Fe:"%D%\xinput1_3.dll" /link /DEF:"%R%\proxies\xinput1_3_x86\exports.def" /IMPLIB:xinput1_3.lib kernel32.lib user32.lib gdi32.lib
