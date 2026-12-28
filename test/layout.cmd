@echo off
rem Builds and runs test\layout_check.cc. No window and no screen needed.
setlocal
cd /d "%~dp0.."
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
set "tools=x64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "tools=arm64"
call "%vs%\VC\Auxiliary\Build\vcvarsall.bat" %tools% >nul || exit /b 1
if not exist build\layout mkdir build\layout
cl /nologo /std:c++17 /utf-8 /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fobuild\layout\ /Febuild\layout\layout.exe test\layout_check.cc user32.lib || exit /b 1
build\layout\layout.exe %*
