@echo off
setlocal
cd /d "%~dp0"

set "VCPKG_TOOLCHAIN=D:/vcpkg/vcpkg-master/vcpkg-master/scripts/buildsystems/vcpkg.cmake"
set "VS_CMAKE=D:\Program Files (x86)\Microsoft Visual Studio\2019\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "CMAKE_EXE=cmake"

where cmake >nul 2>nul
if not errorlevel 1 goto cmake_ready
if exist "%VS_CMAKE%" goto use_vs_cmake
echo [ERR] Cannot find cmake in PATH or Visual Studio bundled CMake.
echo [ERR] Expected: %VS_CMAKE%
pause
exit /b 1

:use_vs_cmake
set "CMAKE_EXE=%VS_CMAKE%"

:cmake_ready

if not exist "%VCPKG_TOOLCHAIN%" (
    echo [ERR] Cannot find vcpkg toolchain file:
    echo       %VCPKG_TOOLCHAIN%
    pause
    exit /b 1
)

echo [INFO] Using CMake: %CMAKE_EXE%
echo [INFO] Using vcpkg: %VCPKG_TOOLCHAIN%

"%CMAKE_EXE%" -S . -B build -G "Visual Studio 16 2019" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN% ^
  "-DCMAKE_SYSTEM_VERSION=10.0.19041.0"
if errorlevel 1 (
    echo [ERR] CMake configure failed.
    pause
    exit /b 1
)

"%CMAKE_EXE%" --build build --config Release
if errorlevel 1 (
    echo [ERR] Build failed.
    pause
    exit /b 1
)

echo [OK] Build succeeded.
pause
