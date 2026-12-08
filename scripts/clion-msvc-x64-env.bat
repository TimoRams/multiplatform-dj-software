@echo off
rem Sets up the MSVC x64 cross environment (ARM64 host -> x64 target), Qt and vcpkg for CLion.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" arm64_amd64 >nul
set VCPKG_ROOT=C:\vcpkg
set VCPKG_DISABLE_METRICS=1
set VCPKG_DEFAULT_HOST_TRIPLET=x64-windows
set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
set PATH=C:\Qt\6.8.3\msvc2022_64\bin;%PATH%
