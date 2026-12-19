@echo off
rem Configures and builds kvmux with MSVC, from any prompt.
rem Qt: set KVMUX_QT_DIR to another kit to override. CMake and Ninja: the ones Qt's installer ships.
setlocal
if not defined KVMUX_QT_DIR set "KVMUX_QT_DIR=C:\Qt\6.x.y\msvc2022_64"
for %%I in ("%KVMUX_QT_DIR%\..\..") do set "QT_ROOT=%%~fI"
set "PATH=%QT_ROOT%\Tools\CMake_64\bin;%QT_ROOT%\Tools\Ninja;%PATH%"

if not defined VSCMD_VER (
	for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS_DIR=%%I"
)
if not defined VSCMD_VER call "%VS_DIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cd /d "%~dp0.."
cmake --preset windows-msvc || exit /b 1
cmake --build --preset windows-msvc || exit /b 1
