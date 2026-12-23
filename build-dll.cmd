@echo off
rem Builds prebuilds\win32-x64\liquidwindows.dll. Needs Visual Studio Build Tools with the C++ desktop workload.
setlocal
cd /d "%~dp0"
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build\dll mkdir build\dll
set "out=prebuilds\win32-x64\liquidwindows"
cl /nologo /std:c++17 /utf-8 /W4 /O2 /MT /EHsc /LD /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fobuild\dll\ ^
  src\host.cc src\engine.cc src\lens.cc src\backdrop.cc src\mag_capture.cc ^
  /link /OUT:%out%.dll /IMPLIB:%out%.lib ^
  d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib dwmapi.lib comctl32.lib magnification.lib user32.lib || exit /b 1
del %out%.exp
