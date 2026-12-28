@echo off
rem Builds and runs test\dll.cc against prebuilds\win32-x64\liquidwindows.dll. "test\dll.cmd ia32" and
rem "test\dll.cmd arm64" test the other two, anything after that goes to the test.
setlocal
cd /d "%~dp0.."
set "arch=x64"
set "rest=%*"
if "%~1"=="x64" set "rest=%2 %3 %4"
if "%~1"=="ia32" set "arch=ia32" & set "rest=%2 %3 %4"
if "%~1"=="arm64" set "arch=arm64" & set "rest=%2 %3 %4"
set "tools=%arch%"
if "%arch%"=="arm64" if /i not "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "tools=amd64_arm64"
if "%arch%"=="ia32" set "tools=amd64_x86"
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -property installationPath`) do set "vs=%%i"
call "%vs%\VC\Auxiliary\Build\vcvarsall.bat" %tools% >nul || exit /b 1
if not exist build\test-%arch% mkdir build\test-%arch%
copy /y prebuilds\win32-%arch%\liquidwindows.dll build\test-%arch% >nul
cl /nologo /std:c++17 /W4 /EHsc /D_CRT_SECURE_NO_WARNINGS /Fobuild\test-%arch%\ /Febuild\test-%arch%\dll-test.exe /DUNICODE /D_UNICODE /DNOMINMAX test\dll.cc src\mag_capture.cc prebuilds\win32-%arch%\liquidwindows.lib user32.lib gdi32.lib dwmapi.lib magnification.lib || exit /b 1
build\test-%arch%\dll-test.exe %rest%
