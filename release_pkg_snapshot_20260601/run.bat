@echo off
setlocal
cd /d "%~dp0"

if not exist "livox_pcl_demo.exe"     goto missing_exe
if not exist "mid360_config1.json"    goto missing_cfg
if not exist "mid360_config2.json"    goto missing_cfg
if not exist "zone_config_1.json"     goto missing_cfg
if not exist "zone_config_2.json"     goto missing_cfg
if not exist "Redis\redis-server.exe" goto missing_redis

echo [INFO] Launching MID360-1 (rear) ...
start "MID360-1 (rear)" cmd /k "livox_pcl_demo.exe mid360_config1.json zone_config_1.json --selfcheck-no-log"
timeout /t 3 /nobreak >nul

echo [INFO] Launching MID360-2 (front) ...
start "MID360-2 (front)" cmd /k "livox_pcl_demo.exe mid360_config2.json zone_config_2.json --selfcheck-no-log"

echo [OK] Two MID360 processes launched. Redis is auto-started by the main process.
echo [HINT] Check the two opened cmd windows for runtime logs.
pause
exit /b 0

:missing_exe
echo [ERR] livox_pcl_demo.exe not found in this directory.
pause & exit /b 1
:missing_cfg
echo [ERR] config json missing. Required pairs: mid360_config1.json + zone_config_1.json, and the _2 pair.
pause & exit /b 1
:missing_redis
echo [ERR] Redis\redis-server.exe missing. Re-run pack.bat at the build host.
pause & exit /b 1
