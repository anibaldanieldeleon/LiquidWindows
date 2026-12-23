@echo off
rem Builds and runs test\lens_check.cc. It draws off screen, so no window opens.
setlocal
cd /d "%~dp0.."
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build\lens mkdir build\lens
cl /nologo /std:c++17 /utf-8 /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fobuild\lens\ /Febuild\lens\lens.exe test\lens_check.cc src\lens.cc d3d11.lib d3dcompiler.lib user32.lib || exit /b 1
build\lens\lens.exe %*
