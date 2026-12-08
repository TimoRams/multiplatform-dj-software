@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" arm64 >nul
if errorlevel 1 exit /b %errorlevel%
set "VCPKG_ROOT=C:\vcpkg"
set "VCPKG_DISABLE_METRICS=1"
set "VCPKG_DEFAULT_HOST_TRIPLET=arm64-windows"
for %%I in ("%~dp0..\build-windows-arm64\qt") do set "CMAKE_PREFIX_PATH=%%~fI"
set "PATH=%CMAKE_PREFIX_PATH%\bin;%PATH%"
