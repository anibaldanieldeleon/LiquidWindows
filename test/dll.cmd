@echo off
rem Builds and runs test\dll.cc against prebuilds\win32-x64\liquidwindows.dll.
setlocal
cd /d "%~dp0.."
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build\dll mkdir build\dll
copy /y prebuilds\win32-x64\liquidwindows.dll build\dll >nul
cl /nologo /std:c++17 /W4 /EHsc /Fobuild\dll\ /Febuild\dll\dll-test.exe test\dll.cc prebuilds\win32-x64\liquidwindows.lib user32.lib gdi32.lib dwmapi.lib || exit /b 1
build\dll\dll-test.exe %*
