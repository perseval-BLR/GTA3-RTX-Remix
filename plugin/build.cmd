@echo off
rem Builds build\gta3_remix_sun.asi (32-bit) with VS 2022 BuildTools.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /LD /D_CRT_SECURE_NO_WARNINGS /I ext\remix src\gta3_remix_sun.cpp ^
   /Fobuild\ /Fe:build\gta3_remix_sun.asi /link /DLL /MACHINE:X86 user32.lib kernel32.lib || exit /b 1
echo built build\gta3_remix_sun.asi
