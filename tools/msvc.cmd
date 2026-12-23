@echo off
rem SPDX-License-Identifier: GPL-3.0-only
rem Run a command inside the MSVC x64 developer environment.
rem Usage (cmd):      tools\msvc.cmd cmake --preset win-x64-debug
rem Usage (git bash): cmd //c "tools\msvc.cmd cmake --build --preset win-x64-debug"
setlocal
set "VSINSTALLER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
set "VSWHERE=%VSINSTALLER%\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
  echo [msvc.cmd] Visual Studio with C++ x64 tools not found. 1>&2
  exit /b 1
)
rem Older VsDevCmd scripts also call vswhere.exe by name.
set "PATH=%VSINSTALLER%;%PATH%"
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not defined VCPKG_ROOT if exist "%USERPROFILE%\vcpkg\vcpkg.exe" set "VCPKG_ROOT=%USERPROFILE%\vcpkg"
%*
exit /b %ERRORLEVEL%
