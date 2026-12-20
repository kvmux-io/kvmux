@echo off
rem Configures and builds kvmux with MSVC, from any prompt, for this computer's processor:
rem x64, or ARM64 on Windows on ARM.
rem Needs KVMUX_QT_DIR: the Qt kit to build against, for example C:\Qt\6.x.y\msvc2022_64.
rem CMake and Ninja: from PATH, or else the ones Qt's installer puts under <Qt>\Tools.
setlocal
if not defined KVMUX_QT_DIR (
	echo Set KVMUX_QT_DIR to your Qt kit, for example C:\Qt\6.x.y\msvc2022_64
	exit /b 1
)
for %%I in ("%KVMUX_QT_DIR%\..\..") do set "QT_ROOT=%%~fI"
where cmake >nul 2>nul || set "PATH=%QT_ROOT%\Tools\CMake_64\bin;%PATH%"
where ninja >nul 2>nul || set "PATH=%QT_ROOT%\Tools\Ninja;%PATH%"

if not defined VSCMD_VER (
	for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS_DIR=%%I"
)
set "VCVARS=vcvars64.bat"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "VCVARS=vcvarsarm64.bat"
if not defined VSCMD_VER call "%VS_DIR%\VC\Auxiliary\Build\%VCVARS%" >nul || exit /b 1

cd /d "%~dp0.."
cmake --preset windows-msvc || exit /b 1
cmake --build --preset windows-msvc || exit /b 1
