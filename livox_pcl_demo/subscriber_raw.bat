@echo off
cd /d "%~dp0"

if not exist "Redis\redis-cli.exe" (
    echo [ERR] Missing file: Redis\redis-cli.exe
    pause
    exit /b 1
)

echo ========================================
echo  redis-cli PSUBSCRIBE mid360:*
echo  Shows raw JSON as the customer sees it
echo  Close this window to stop
echo ========================================
echo.

"Redis\redis-cli.exe" -h 127.0.0.1 -p 6379 PSUBSCRIBE mid360:*

pause
