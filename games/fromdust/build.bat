@echo off
rem Builds viewpoint-freecam for From Dust into dist\fromdust\dinput8.dll (32-bit; intermediate
rem files: build\fromdust\). Needs VS 2022 Build Tools (x86 tools).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
set "B=%~dp0..\..\build\fromdust"
set "D=%~dp0..\..\dist\fromdust"
if not exist "%B%" mkdir "%B%"
if not exist "%D%" mkdir "%D%"
cd /d "%B%"
cl /nologo /O1 /std:c++17 /EHa /LD /MT /I "%~dp0..\.." "%~dp0freecam.cpp" /Fe:"%D%\dinput8.dll" /link /DEF:"%~dp0exports.def" /IMPLIB:dinput8.lib kernel32.lib user32.lib gdi32.lib
