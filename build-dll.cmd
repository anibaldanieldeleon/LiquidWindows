@echo off
rem Builds prebuilds\win32-x64\liquidwindows.dll. "build-dll arm64" and "build-dll ia32" build the other two, into
rem their own folders. Needs Visual Studio Build Tools with the C++ desktop workload (and its ARM64 part).
setlocal
cd /d "%~dp0"
set "arch=%~1"
if "%arch%"=="" set "arch=x64"
set "tools=%arch%"
if "%arch%"=="arm64" if /i not "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "tools=amd64_arm64"
if "%arch%"=="ia32" set "tools=amd64_x86"
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvarsall.bat" %tools% >nul || exit /b 1
if not exist build\dll-%arch% mkdir build\dll-%arch%
if not exist prebuilds\win32-%arch% mkdir prebuilds\win32-%arch%
set "out=prebuilds\win32-%arch%\liquidwindows"
cl /nologo /std:c++17 /utf-8 /W4 /O2 /MT /EHsc /LD /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fobuild\dll-%arch%\ ^
  src\host.cc src\engine.cc src\lens.cc src\backdrop.cc src\mag_capture.cc ^
  /link /OUT:%out%.dll /IMPLIB:%out%.lib ^
  d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib dwmapi.lib comctl32.lib magnification.lib user32.lib gdi32.lib advapi32.lib || exit /b 1
del %out%.exp
