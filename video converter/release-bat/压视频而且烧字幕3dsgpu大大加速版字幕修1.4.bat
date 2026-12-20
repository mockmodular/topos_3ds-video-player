
@echo off
chcp 65001 >nul

REM ==========================================
REM 1. 基础配置
REM ==========================================
set "OUT_DIR=%~dp0"
set MAX_JOBS=8

if "%~1"=="" (
    echo [提示] 请直接将包含视频的文件或文件夹拖动到此 .bat 文件的【图标】上！
    pause
    exit /b
)

REM ==========================================
REM 2. 解析拖入的内容
REM ==========================================
:PARSE_LOOP
if "%~1"=="" goto FINISH

if exist "%~1\" (
    echo [扫描文件夹] "%~1"
    for /r "%~1" %%F in (*.mkv *.mp4) do (
        call :DO_ENCODE "%%~fF"
    )
) else (
    if /i "%~x1"==".mkv" call :DO_ENCODE "%~1"
    if /i "%~x1"==".mp4" call :DO_ENCODE "%~1"
)

shift
goto PARSE_LOOP

:FINISH
echo.
echo ===============================================
echo 当前拖入的所有视频已全部分配完毕！
echo 请查看弹出的 FFmpeg 窗口观看实时转码进度。
echo 本窗口 5 秒后自动关闭。
echo ===============================================
timeout /t 5 >nul
exit /b

REM ==========================================
REM 3. 转码与排队控制模块
REM ==========================================
:DO_ENCODE
set "FILE_IN=%~1"
set "FILE_DIR=%~dp1"
set "FILE_NAME=%~n1"
set "SUB_FILE="

for %%S in ("%FILE_DIR%%FILE_NAME%*sc*.ssa") do set "SUB_FILE=%%~fS"

if not defined SUB_FILE (
    for %%S in ("%FILE_DIR%%FILE_NAME%*sc*.ass") do set "SUB_FILE=%%~fS"
)

if not defined SUB_FILE (
    if exist "%FILE_DIR%%FILE_NAME%.ass" set "SUB_FILE=%FILE_DIR%%FILE_NAME%.ass"
    if exist "%FILE_DIR%%FILE_NAME%.ssa" set "SUB_FILE=%FILE_DIR%%FILE_NAME%.ssa"
)

if not defined SUB_FILE (
    echo [警告] 找不到对应的字幕文件，已跳过: "%FILE_NAME%"
    exit /b
)

REM 处理字幕路径转义
set "SUB_ESC=%SUB_FILE:\=/%"
set "SUB_ESC=%SUB_ESC::=\:%"

set "FILE_OUT=%OUT_DIR%%FILE_NAME%.mkv"

if exist "%FILE_OUT%" (
    echo [跳过] 已经存在: "%FILE_OUT%"
    exit /b
)

:WAIT_SLOT
set ACTIVE=0
for /f %%A in ('tasklist ^| find /c /i "ffmpeg.exe"') do set ACTIVE=%%A

if %ACTIVE% GEQ %MAX_JOBS% (
    timeout /t 2 /nobreak >nul
    goto WAIT_SLOT
)

echo [开始处理] "%FILE_NAME%"

REM 启动转码 (已修复 zscale 滤镜中的 spline 为 spline36)
ffmpeg -nostdin -y -stats -stats_period 1 ^
  -i "%FILE_IN%" ^
  -vf "crop='min(iw,ih*400/240)':ih,subtitles='%SUB_ESC%',scale=w=-2:h=240:flags=spline:out_color_matrix=bt709,format=yuv420p" ^
  -c:v h264_nvenc -preset p7 -tune hq -rc vbr -cq 14 -b:v 0 -maxrate 5M -bufsize 10M -fps_mode cfr ^
  -profile:v high -level 3.1 ^
  -bf 4 -refs 4 -b_ref_mode middle -multipass 2 ^
  -spatial-aq 1 -temporal-aq 1 -aq-strength 15 ^
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 ^
  -c:a aac -b:a 192k -ac 2 -ar 48000 ^
  "%FILE_OUT%"

pause
exit /b