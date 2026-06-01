@echo off
setlocal
cd /d "%~dp0"

set "REDIS_HOST=192.168.192.118"
set "REDIS_PORT=6379"
set "CHANNEL_PATTERN=mid360:*"

if not exist "Redis\redis-cli.exe" (
    echo [ERR] Missing file: Redis\redis-cli.exe
    pause
    exit /b 1
)

if not exist "parsed_mid360_view.ps1" (
    echo [ERR] Missing file: parsed_mid360_view.ps1
    pause
    exit /b 1
)

echo [INFO] Starting raw redis-cli window...
start "MID360 Raw Redis CLI" cmd /k ""%~dp0Redis\redis-cli.exe" --raw -h %REDIS_HOST% -p %REDIS_PORT% PSUBSCRIBE %CHANNEL_PATTERN%"

echo [INFO] Starting parsed parameter window...
start "MID360 Parsed View" powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0parsed_mid360_view.ps1" -RedisHost %REDIS_HOST% -RedisPort %REDIS_PORT% -ChannelPattern %CHANNEL_PATTERN%

echo [OK] Two windows started.
exit /b 0

puase
