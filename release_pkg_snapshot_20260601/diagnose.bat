@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

REM ==========================================================
REM   MID360 Demo 自检脚本 (Diagnostic / Self-Check)
REM   - 从 run.bat 解析出要启动的雷达 ID 列表（run.bat 是真相源）
REM   - 对每个雷达顺序运行 --selfcheck-only
REM   - 每个雷达生成 selfcheck_*.log 日志
REM
REM   工作机制：
REM     扫描 run.bat 每一行，匹配
REM         livox_pcl_demo.exe <空白> mid360_config<ID>.json <空白> zone_config_<ID>.json
REM     mid 的 ID 必须和 zone 的 ID 一致（正则用反向引用 \1）。
REM     这样用户在 run.bat 加一行 start ... mid360_config3.json zone_config_3.json
REM     diagnose.bat 自动会多检查一个雷达，不需要改本脚本。
REM
REM   编码说明：本 .bat 以 GBK (CP936) 保存；bat 自身的中文 echo
REM   由 cmd 按系统 ACP=936 读取，与默认 console 匹配。只在调用
REM   livox_pcl_demo.exe 前后用 chcp 65001/936 临时切换 console，
REM   让 exe 的 UTF-8 stdout 正常显示。chcp 65001 区间内不允许
REM   中文 echo。
REM ==========================================================

if not exist "livox_pcl_demo.exe"     goto missing_exe
if not exist "Redis\redis-server.exe" goto missing_redis
if not exist "run.bat"                goto missing_runbat

REM ---- 从 run.bat 解析雷达 ID 列表 ----
set "PAIR_COUNT=0"
set "PAIR_IDS="
for /f "usebackq delims=" %%I in (`powershell -NoProfile -Command "Get-Content run.bat -Encoding Default | ForEach-Object { if ($_ -match 'livox_pcl_demo\.exe\s+mid360_config(\S+?)\.json\s+zone_config_\1\.json') { $Matches[1] } } | Select-Object -Unique"`) do (
    set /a PAIR_COUNT+=1
    set "PAIR_IDS=!PAIR_IDS! %%I"
)

if !PAIR_COUNT! equ 0 (
    echo.
    echo [错误] 未能从 run.bat 解析出任何雷达启动行。
    echo        预期 run.bat 含形如下面的行：
    echo            ... livox_pcl_demo.exe mid360_config1.json zone_config_1.json ...
    echo        mid 和 zone 的 ID 必须一致（例如都是 1，或都是 2）。
    pause
    exit /b 1
)

REM ---- 校验每个 ID 对应的配置文件实际存在 ----
set "MISSING="
for %%I in (!PAIR_IDS!) do (
    if not exist "mid360_config%%I.json" set "MISSING=!MISSING! mid360_config%%I.json"
    if not exist "zone_config_%%I.json"  set "MISSING=!MISSING! zone_config_%%I.json"
)
if defined MISSING (
    echo.
    echo [错误] run.bat 引用了下列配置文件，但当前目录下不存在：
    for %%F in (!MISSING!) do echo        - %%F
    pause
    exit /b 1
)

echo.
echo ==========================================================
echo   MID360 Demo 自检 (Self-Check)
echo ==========================================================
echo.
echo [信息] 从 run.bat 解析出 !PAIR_COUNT! 个雷达（ID:!PAIR_IDS! ）。
echo [信息] 将依次对每个雷达执行自检，不会打开可视化窗口。
echo [信息] 每个雷达约 25 秒。继续之前请确认：
echo        - Livox Viewer 2 已完全关闭
echo        - 没有残留的 livox_pcl_demo.exe 进程
echo        - 所有雷达均已上电
echo.
pause

echo.
echo [信息] 检查并清理残留的 livox_pcl_demo 进程...
tasklist /FI "IMAGENAME eq livox_pcl_demo.exe" 2>nul | find /I "livox_pcl_demo.exe" >nul
if not errorlevel 1 (
    echo [警告] 发现残留进程，正在结束...
    taskkill /F /IM livox_pcl_demo.exe >nul 2>&1
    timeout /t 2 /nobreak >nul
)

REM ---- 依次跑自检（call 子例程避免 for 嵌套 if 的括号陷阱）----
set "IDX=0"
set "FAIL_COUNT=0"
for %%I in (!PAIR_IDS!) do call :run_one %%I

echo.
echo ==========================================================
echo   自检结果汇总（共 !PAIR_COUNT! 个，失败 !FAIL_COUNT! 个）
echo ==========================================================
for %%I in (!PAIR_IDS!) do call :show_status %%I
echo.
echo   生成的日志文件：
for /f "delims=" %%F in ('dir /b /od selfcheck_*.log 2^>nul') do (
    echo     %%~fF
)
echo.
if !FAIL_COUNT! equ 0 (
    echo [成功] 所有雷达均通过自检，可以运行 run.bat 启动可视化。
) else (
    echo [错误] 有 !FAIL_COUNT! 个雷达自检失败。
    echo        - 请查看上方每行 [CHECK] 输出和 "->" 开头的修复建议
    echo        - 将对应的 selfcheck_*.log 文件反馈给开发人员
)
echo ==========================================================
pause
exit /b 0


REM ==========================================================
REM 子例程：跑单个雷达的自检
REM   %1 = ID（例如 1、2、3）
REM ==========================================================
:run_one
set "CUR_ID=%~1"
set /a IDX+=1
echo.
echo ----------------------------------------------------------
echo   [!IDX!/!PAIR_COUNT!] MID360 配置 !CUR_ID! 自检
echo ----------------------------------------------------------
chcp 65001 >nul
livox_pcl_demo.exe --selfcheck-only mid360_config!CUR_ID!.json zone_config_!CUR_ID!.json
set "RC=!ERRORLEVEL!"
chcp 936 >nul

if !RC! equ 0 (
    set "STATUS_!CUR_ID!=通过"
) else (
    set "STATUS_!CUR_ID!=失败  退出码=!RC!"
    set /a FAIL_COUNT+=1
)

if !IDX! lss !PAIR_COUNT! (
    echo.
    echo [信息] 等待 3 秒以释放网络端口...
    timeout /t 3 /nobreak >nul
)
goto :eof

REM ==========================================================
REM 子例程：显示单个雷达的状态
REM   %1 = ID
REM ==========================================================
:show_status
echo   MID360 配置 %~1 : !STATUS_%~1!
goto :eof


:missing_exe
echo [错误] 当前目录下未找到 livox_pcl_demo.exe。
pause ^& exit /b 1
:missing_redis
echo [错误] 缺少 Redis\redis-server.exe，请在打包机重新执行 pack.bat。
pause ^& exit /b 1
:missing_runbat
echo [错误] 当前目录下未找到 run.bat。
echo        diagnose.bat 从 run.bat 中解析要检测的雷达数量与配置。
pause ^& exit /b 1
