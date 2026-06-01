@echo off
setlocal
cd /d "%~dp0"

echo [INFO] Work dir: %CD%

if not exist "build\Release" mkdir "build\Release"
if not exist "build\Release" goto fail_mkdir

if not exist "config\mid360_config1.json" goto missing_mid360_1
if not exist "config\mid360_config2.json" goto missing_mid360_2
if not exist "config\zone_config_1.json" goto missing_zone_1
if not exist "config\zone_config_2.json" goto missing_zone_2
if not exist "Redis\redis-server.exe" goto missing_redis_server
if not exist "Redis\redis-cli.exe" goto missing_redis_cli
if not exist "build\Release\livox_pcl_demo.exe" goto missing_app

copy /Y "config\mid360_config1.json" "build\Release\" || goto fail_copy
copy /Y "config\mid360_config2.json" "build\Release\" || goto fail_copy
copy /Y "config\zone_config_1.json" "build\Release\" || goto fail_copy
copy /Y "config\zone_config_2.json" "build\Release\" || goto fail_copy

echo [INFO] Starting Redis server...
start "Redis Server" cmd /k ""Redis\redis-server.exe" "Redis\redis.windows.conf""
timeout /t 2 /nobreak >nul

rem echo [INFO] Starting Redis test subscriber (raw): redis-cli PSUBSCRIBE mid360:*
rem start "Redis Subscriber" cmd /k ""Redis\redis-cli.exe" -h 127.0.0.1 -p 6379 PSUBSCRIBE mid360:*"

echo [INFO] Starting redis_subscriber (formatted output)...
start "Redis Subscriber" cmd /k ""redis_subscriber\build\Release\redis_subscriber.exe" 127.0.0.1 6379 mid360:*"
timeout /t 1 /nobreak >nul

echo [INFO] Starting MID360 processes...
start "MID360-1" cmd /k ""build\Release\livox_pcl_demo.exe" "build\Release\mid360_config1.json" "build\Release\zone_config_1.json""
start "MID360-2" cmd /k ""build\Release\livox_pcl_demo.exe" "build\Release\mid360_config2.json" "build\Release\zone_config_2.json""

echo [OK] once.bat finished launching processes. Check the opened windows for runtime logs.
pause
exit /b 0

:fail_mkdir
echo [ERR] Failed to create build\Release directory.
pause
exit /b 1

:missing_mid360_1
echo [ERR] Missing file: config\mid360_config1.json
pause
exit /b 1

:missing_mid360_2
echo [ERR] Missing file: config\mid360_config2.json
pause
exit /b 1

:missing_zone_1
echo [ERR] Missing file: config\zone_config_1.json
pause
exit /b 1

:missing_zone_2
echo [ERR] Missing file: config\zone_config_2.json
pause
exit /b 1

:missing_redis_server
echo [ERR] Missing file: Redis\redis-server.exe
pause
exit /b 1

:missing_redis_cli
echo [ERR] Missing file: Redis\redis-cli.exe
pause
exit /b 1

:missing_app
echo [ERR] Missing file: build\Release\livox_pcl_demo.exe
echo [HINT] Run make.bat first to build Release executable.
pause
exit /b 1

:fail_copy
echo [ERR] Failed to copy config files to build\Release.
pause
exit /b 1
