@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

rem ============================================================
rem  pack.bat - One-click Release Package Builder
rem  Usage:    pack.bat [version_tag] [--allow-vs2019]
rem  Example:  pack.bat v1.0
rem            pack.bat v0.1-test --allow-vs2019
rem
rem  Default toolchain is VS2022 (the production target).
rem  Pass --allow-vs2019 to fall back to VS2019 if VS2022 is not
rem  installed yet.
rem ============================================================

rem ---- parse args ----
set "VERSION="
set "ALLOW_VS2019=0"

:parse_args
if "%~1"=="" goto args_done
if /I "%~1"=="--allow-vs2019" (
    set "ALLOW_VS2019=1"
    shift
    goto parse_args
)
if not defined VERSION (
    set "VERSION=%~1"
    shift
    goto parse_args
)
shift
goto parse_args
:args_done

if not defined VERSION set "VERSION=snapshot"

for /f %%I in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd"') do set "DATE_TAG=%%I"
set "PKG_DIR=..\release_pkg_!VERSION!_!DATE_TAG!"

rem ---- vcpkg toolchain ----
if defined VCPKG_ROOT (
    set "VCPKG_TOOLCHAIN=!VCPKG_ROOT!\scripts\buildsystems\vcpkg.cmake"
) else (
    set "VCPKG_TOOLCHAIN=D:/vcpkg/vcpkg-master/vcpkg-master/scripts/buildsystems/vcpkg.cmake"
)

if not exist "!VCPKG_TOOLCHAIN!" (
    echo [ERR] vcpkg toolchain not found:
    echo       !VCPKG_TOOLCHAIN!
    echo [HINT] Set the VCPKG_ROOT environment variable to your vcpkg root,
    echo        or install vcpkg at the default path.
    pause
    exit /b 1
)

rem ============================================================
rem  Detect Visual Studio: try VS2022 first, then VS2019 if allowed
rem ============================================================
set "VS_CMAKE="
set "VS_GENERATOR="

call :find_vs2022_cmake
if defined VS_CMAKE (
    set "VS_GENERATOR=Visual Studio 17 2022"
    echo [INFO] Found VS2022 cmake: !VS_CMAKE!
    goto vs_ready
)

echo [WARN] VS2022 cmake not found in common install paths.

if "!ALLOW_VS2019!"=="1" (
    echo [INFO] --allow-vs2019 specified, trying VS2019 ...
    call :find_vs2019_cmake
    if defined VS_CMAKE (
        set "VS_GENERATOR=Visual Studio 16 2019"
        echo [INFO] Using VS2019 cmake: !VS_CMAKE!
        goto vs_ready
    )
    echo [ERR] VS2019 cmake also not found.
    goto vs_install_help
)

echo.
echo [ERR] VS2022 is required (production toolchain).
goto vs_install_help

:vs_install_help
echo.
echo [HELP] Install Visual Studio 2022 Community:
echo        https://visualstudio.microsoft.com/downloads/
echo        Workload   : "Desktop development with C++"
echo        Components : Windows 10/11 SDK + CMake tools
echo.
echo        Or rerun with --allow-vs2019 to use VS2019 temporarily:
echo            pack.bat !VERSION! --allow-vs2019
echo.
pause
exit /b 1

:vs_ready

rem ---- check Livox SDK2 static lib ----
set "LIVOX_LIB=..\Livox-SDK2-master\Livox-SDK2-master\build\sdk_core\Release\livox_lidar_sdk_static.lib"
if not exist "!LIVOX_LIB!" (
    echo [ERR] Livox SDK2 static lib not found:
    echo       !LIVOX_LIB!
    echo [HINT] Build Livox SDK2 first ^(open a VS2022 Developer PowerShell,
    echo        cd Livox-SDK2-master\Livox-SDK2-master, mkdir build ^&^& cd build,
    echo        cmake .. -G "Visual Studio 17 2022" -A x64, cmake --build . --config Release^).
    pause
    exit /b 1
)

echo [INFO] CMake     : !VS_CMAKE!
echo [INFO] Generator : !VS_GENERATOR!
echo [INFO] vcpkg     : !VCPKG_TOOLCHAIN!
echo [INFO] Version   : !VERSION!
echo [INFO] Output    : !PKG_DIR!

rem ============================================================
rem  Step 1: Build livox_pcl_demo (main program)
rem ============================================================
echo.
echo [=== Step 1/4: Building livox_pcl_demo ===]

rem -- force-fresh CMake configure (defends against stale cache from a different source path or VS version)
if exist "build\CMakeCache.txt"   del /q "build\CMakeCache.txt"   >nul 2>&1
if exist "build\CMakeFiles"       rmdir /s /q "build\CMakeFiles"  >nul 2>&1

rem -- purge stale runtime DLLs from a prior vcpkg ABI era (e.g. vc142 leftovers
rem    after vcpkg was rebuilt for VS2022 vc143). Also delete the EXE to force a
rem    re-link so vcpkg's applocal-deploy hook re-populates the latest DLLs.
if exist "build\Release" (
    echo [INFO] Purging stale DLLs/PDBs in build\Release to avoid mixed ABI in package ...
    del /q "build\Release\*.dll" >nul 2>&1
    del /q "build\Release\*.pdb" >nul 2>&1
    del /q "build\Release\livox_pcl_demo.exe" >nul 2>&1
)

"!VS_CMAKE!" -S . -B build -G "!VS_GENERATOR!" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=!VCPKG_TOOLCHAIN! ^
  "-DCMAKE_SYSTEM_VERSION=10.0.19041.0"
if errorlevel 1 (
    echo [ERR] Configure failed for livox_pcl_demo.
    pause
    exit /b 1
)

"!VS_CMAKE!" --build build --config Release
if errorlevel 1 (
    echo [ERR] Build failed for livox_pcl_demo.
    pause
    exit /b 1
)

rem ============================================================
rem  Step 2: Build redis_subscriber (dev tool, NOT shipped)
rem ============================================================
echo.
echo [=== Step 2/4: Building redis_subscriber (dev tool) ===]

if exist "redis_subscriber\build\CMakeCache.txt"  del /q "redis_subscriber\build\CMakeCache.txt"  >nul 2>&1
if exist "redis_subscriber\build\CMakeFiles"      rmdir /s /q "redis_subscriber\build\CMakeFiles" >nul 2>&1

if exist "redis_subscriber\build\Release" (
    del /q "redis_subscriber\build\Release\*.dll" >nul 2>&1
    del /q "redis_subscriber\build\Release\*.pdb" >nul 2>&1
    del /q "redis_subscriber\build\Release\redis_subscriber.exe" >nul 2>&1
)

"!VS_CMAKE!" -S redis_subscriber -B redis_subscriber\build ^
  -G "!VS_GENERATOR!" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=!VCPKG_TOOLCHAIN! ^
  "-DCMAKE_SYSTEM_VERSION=10.0.19041.0"
if errorlevel 1 (
    echo [ERR] Configure failed for redis_subscriber.
    pause
    exit /b 1
)

"!VS_CMAKE!" --build redis_subscriber\build --config Release
if errorlevel 1 (
    echo [ERR] Build failed for redis_subscriber.
    pause
    exit /b 1
)

rem ============================================================
rem  Step 3: Assemble release package
rem ============================================================
echo.
echo [=== Step 3/4: Assembling package ===]

if exist "!PKG_DIR!" rmdir /s /q "!PKG_DIR!"
mkdir "!PKG_DIR!"
mkdir "!PKG_DIR!\Redis"

rem -- Main exe + DLLs (no bin/, no livox_lidar_sdk_shared.dll: SDK is statically linked) --
echo [COPY] livox_pcl_demo.exe + dependencies
copy /Y "build\Release\livox_pcl_demo.exe" "!PKG_DIR!\" >nul || goto copy_fail
copy /Y "build\Release\*.dll" "!PKG_DIR!\" >nul || goto copy_fail

rem -- Config files --
echo [COPY] Config files
copy /Y "config\mid360_config1.json" "!PKG_DIR!\" >nul || goto copy_fail
copy /Y "config\mid360_config2.json" "!PKG_DIR!\" >nul || goto copy_fail
copy /Y "config\zone_config_1.json"  "!PKG_DIR!\" >nul || goto copy_fail
copy /Y "config\zone_config_2.json"  "!PKG_DIR!\" >nul || goto copy_fail

rem -- Redis server (main.cpp auto-launches Redis\redis-server.exe at runtime) --
echo [COPY] Redis server
copy /Y "Redis\redis-server.exe"      "!PKG_DIR!\Redis\" >nul || goto copy_fail
copy /Y "Redis\redis-cli.exe"         "!PKG_DIR!\Redis\" >nul || goto copy_fail
copy /Y "Redis\redis.windows.conf"    "!PKG_DIR!\Redis\" >nul || goto copy_fail

rem -- vc_redist (bundle only if pre-staged) --
set "VCREDIST_BUNDLED=0"
if exist "vc_redist.x64.exe" (
    echo [COPY] vc_redist.x64.exe
    copy /Y "vc_redist.x64.exe" "!PKG_DIR!\" >nul || goto copy_fail
    set "VCREDIST_BUNDLED=1"
) else (
    echo [WARN] vc_redist.x64.exe not pre-staged. README will give download link.
)

rem -- Customer docs: nothing to copy (project decided not to ship per-customer
rem    field-spec md anymore; the README.txt below is the only doc in the package).

rem ============================================================
rem  Step 4: Generate run.bat (echo-based) + copy diagnose.bat (template) + README.txt
rem
rem  - run.bat is regenerated via `echo > file` as before; it stays
rem    English/ASCII so no encoding concerns.
rem  - diagnose.bat is shipped from a GBK (CP936, CRLF) template at
rem    release_template\diagnose.bat. cmd.exe on zh-CN Windows reads
rem    bat files using the system ANSI code page (CP936), so the bat
rem    MUST be GBK for cmd to tokenize Chinese echo lines correctly
rem    (UTF-8 bytes get re-grouped by cmd's CP936 reader and randomly
rem    split echo lines into bogus commands).
rem  - The template itself does NOT chcp 65001 at the top. Instead it
rem    wraps each `livox_pcl_demo.exe --selfcheck-only ...` call with
rem    `chcp 65001 >nul` ... `chcp 936 >nul` so the exe's UTF-8 stdout
rem    renders correctly on screen, while the surrounding GBK bat
rem    lines are still parsed by cmd under CP936.
rem  - To edit the template: edit as UTF-8 in your editor for sanity,
rem    then run release_template\_to_gbk.ps1 to convert it back to GBK.
rem  - We copy (not echo) the template because `echo > file` would
rem    re-encode the Chinese through the OEM code page and break it.
rem  - diagnose.bat parses run.bat (via an inline powershell regex) to
rem    discover which lidar IDs to self-check. Users add a new lidar
rem    by appending one `start ... livox_pcl_demo.exe mid360_configN
rem    .json zone_config_N.json` line to run.bat -- diagnose.bat picks
rem    that up automatically with no template edit needed.
rem ============================================================
echo.
echo [=== Step 4/4: Generating run.bat / copying diagnose.bat / README.txt ===]

call :write_runbat "!PKG_DIR!\run.bat"

if not exist "release_template\diagnose.bat" (
    echo [ERR] release_template\diagnose.bat missing.
    pause
    exit /b 1
)
copy /Y /B "release_template\diagnose.bat" "!PKG_DIR!\diagnose.bat" >nul || goto copy_fail

call :write_readme "!PKG_DIR!\README.txt"

echo.
echo [INFO] ======================================================
echo [INFO]  Package created at:
echo [INFO]  !PKG_DIR!
echo [INFO] ======================================================
echo.
echo Top-level files:
dir /b /a-d "!PKG_DIR!"
echo.

set DLL_COUNT=0
for /f %%i in ('dir "!PKG_DIR!\*.dll" /b 2^>nul ^| %SystemRoot%\System32\find.exe /c /v ""') do set DLL_COUNT=%%i
echo [INFO] Total DLLs : !DLL_COUNT!
echo [INFO] Generator  : !VS_GENERATOR!

if "!VCREDIST_BUNDLED!"=="0" (
    echo [REMINDER] vc_redist.x64.exe NOT bundled. See README.txt for download link.
)
echo [REMINDER] Customer machine must install vc_redist.x64.exe once before running run.bat.
pause
exit /b 0

:copy_fail
echo [ERR] File copy failed. Check disk space and permissions.
pause
exit /b 1


rem ============================================================
rem  Subroutine: locate VS2022 bundled cmake
rem  Strategy:
rem    1) vswhere (works regardless of install path - VS Installer
rem       lives at a fixed location and tracks every VS instance,
rem       including custom drives like E:\Tools\VS\)
rem    2) fall back to common Program Files paths if vswhere missing
rem  Note: vswhere output is captured via temp file to dodge
rem        cmd's quoting nightmare around for /f + paths with spaces.
rem ============================================================
:find_vs2022_cmake
set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "!VSWHERE!" (
    "!VSWHERE!" -nologo -version "[17.0,18.0)" -property installationPath > "%TEMP%\_vs2022_path.txt" 2>nul
    for /f "usebackq tokens=* delims=" %%I in ("%TEMP%\_vs2022_path.txt") do (
        if not defined VS_CMAKE (
            set "CAND=%%I\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
            if exist "!CAND!" set "VS_CMAKE=!CAND!"
        )
    )
    del "%TEMP%\_vs2022_path.txt" >nul 2>&1
    if defined VS_CMAKE goto :eof
)
for %%E in (Community Professional Enterprise BuildTools) do (
    for %%D in ("C:\Program Files" "D:\Program Files" "E:\Program Files") do (
        set "P=%%~D\Microsoft Visual Studio\2022\%%E\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
        if not defined VS_CMAKE if exist "!P!" set "VS_CMAKE=!P!"
    )
)
goto :eof

rem ============================================================
rem  Subroutine: locate VS2019 bundled cmake
rem ============================================================
:find_vs2019_cmake
set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "!VSWHERE!" (
    "!VSWHERE!" -nologo -version "[16.0,17.0)" -property installationPath > "%TEMP%\_vs2019_path.txt" 2>nul
    for /f "usebackq tokens=* delims=" %%I in ("%TEMP%\_vs2019_path.txt") do (
        if not defined VS_CMAKE (
            set "CAND=%%I\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
            if exist "!CAND!" set "VS_CMAKE=!CAND!"
        )
    )
    del "%TEMP%\_vs2019_path.txt" >nul 2>&1
    if defined VS_CMAKE goto :eof
)
for %%E in (Community Professional Enterprise BuildTools) do (
    for %%D in ("C:\Program Files (x86)" "D:\Program Files (x86)" "E:\Program Files (x86)") do (
        set "P=%%~D\Microsoft Visual Studio\2019\%%E\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
        if not defined VS_CMAKE if exist "!P!" set "VS_CMAKE=!P!"
    )
)
goto :eof


rem ============================================================
rem  Subroutine: write the release-only run.bat
rem ============================================================
:write_runbat
set "TARGET=%~1"
> "%TARGET%" echo @echo off
>>"%TARGET%" echo setlocal
>>"%TARGET%" echo cd /d "%%~dp0"
>>"%TARGET%" echo.
>>"%TARGET%" echo if not exist "livox_pcl_demo.exe"     goto missing_exe
>>"%TARGET%" echo if not exist "mid360_config1.json"    goto missing_cfg
>>"%TARGET%" echo if not exist "mid360_config2.json"    goto missing_cfg
>>"%TARGET%" echo if not exist "zone_config_1.json"     goto missing_cfg
>>"%TARGET%" echo if not exist "zone_config_2.json"     goto missing_cfg
>>"%TARGET%" echo if not exist "Redis\redis-server.exe" goto missing_redis
>>"%TARGET%" echo.
>>"%TARGET%" echo echo [INFO] Launching MID360-1 ^(rear^) ...
>>"%TARGET%" echo start "MID360-1 (rear)" cmd /k "livox_pcl_demo.exe mid360_config1.json zone_config_1.json --selfcheck-no-log"
>>"%TARGET%" echo timeout /t 3 /nobreak ^>nul
>>"%TARGET%" echo.
>>"%TARGET%" echo echo [INFO] Launching MID360-2 ^(front^) ...
>>"%TARGET%" echo start "MID360-2 (front)" cmd /k "livox_pcl_demo.exe mid360_config2.json zone_config_2.json --selfcheck-no-log"
>>"%TARGET%" echo.
>>"%TARGET%" echo echo [OK] Two MID360 processes launched. Redis is auto-started by the main process.
>>"%TARGET%" echo echo [HINT] Check the two opened cmd windows for runtime logs.
>>"%TARGET%" echo pause
>>"%TARGET%" echo exit /b 0
>>"%TARGET%" echo.
>>"%TARGET%" echo :missing_exe
>>"%TARGET%" echo echo [ERR] livox_pcl_demo.exe not found in this directory.
>>"%TARGET%" echo pause ^& exit /b 1
>>"%TARGET%" echo :missing_cfg
>>"%TARGET%" echo echo [ERR] config json missing. Required pairs: mid360_config1.json + zone_config_1.json, and the _2 pair.
>>"%TARGET%" echo pause ^& exit /b 1
>>"%TARGET%" echo :missing_redis
>>"%TARGET%" echo echo [ERR] Redis\redis-server.exe missing. Re-run pack.bat at the build host.
>>"%TARGET%" echo pause ^& exit /b 1
goto :eof


rem ============================================================
rem  Subroutine: write README.txt
rem ============================================================
:write_readme
set "TARGET=%~1"
> "%TARGET%" echo MID360 Release Package - Deployment Guide
>>"%TARGET%" echo ============================================================
>>"%TARGET%" echo.
>>"%TARGET%" echo 1. First-time setup
>>"%TARGET%" echo --------------------
>>"%TARGET%" echo Install Visual C++ Redistributable x64 ONCE on the target PC:
if "!VCREDIST_BUNDLED!"=="1" (
    >>"%TARGET%" echo   - Double-click vc_redist.x64.exe in this directory ^(admin rights required^).
) else (
    >>"%TARGET%" echo   - Download from: https://aka.ms/vs/17/release/vc_redist.x64.exe
    >>"%TARGET%" echo   - Run it once with admin rights.
)
>>"%TARGET%" echo.
>>"%TARGET%" echo 2. Configure Redis connection
>>"%TARGET%" echo -----------------------------
>>"%TARGET%" echo Edit zone_config_1.json and zone_config_2.json:
>>"%TARGET%" echo   "redis": {
>>"%TARGET%" echo     "host":     "127.0.0.1",   // change to your Redis host
>>"%TARGET%" echo     "port":     6379,
>>"%TARGET%" echo     "username": "",
>>"%TARGET%" echo     "password": "",
>>"%TARGET%" echo     "channel":  "mid360:rear:clusters"  or  "mid360:front:clusters"
>>"%TARGET%" echo   }
>>"%TARGET%" echo.
>>"%TARGET%" echo 3. Launch
>>"%TARGET%" echo ---------
>>"%TARGET%" echo Double-click run.bat. Two cmd windows will open:
>>"%TARGET%" echo   - MID360-1 ^(rear^)
>>"%TARGET%" echo   - MID360-2 ^(front^)
>>"%TARGET%" echo Redis server is auto-started by the main process from Redis\redis-server.exe.
>>"%TARGET%" echo.
>>"%TARGET%" echo 4. Troubleshooting
>>"%TARGET%" echo ------------------
>>"%TARGET%" echo - "MSVCP140.dll missing" or "VCRUNTIME140.dll missing":
>>"%TARGET%" echo     install vc_redist.x64.exe ^(step 1^).
>>"%TARGET%" echo - "Cannot connect to LiDAR":
>>"%TARGET%" echo     check IP fields in mid360_config1.json / mid360_config2.json.
>>"%TARGET%" echo - "Redis connect timeout":
>>"%TARGET%" echo     check zone_config_*.json redis.host/port; check firewall.
>>"%TARGET%" echo - "Window flashes and closes":
>>"%TARGET%" echo     open cmd, cd to this dir, run livox_pcl_demo.exe directly to see the error.
>>"%TARGET%" echo.
>>"%TARGET%" echo 5. Channel mapping
>>"%TARGET%" echo ------------------
>>"%TARGET%" echo MID360-1 -^> publishes to channel from zone_config_1.json ^(default mid360:rear:clusters^)
>>"%TARGET%" echo MID360-2 -^> publishes to channel from zone_config_2.json ^(default mid360:front:clusters^)
goto :eof
