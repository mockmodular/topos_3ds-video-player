@echo off
chcp 65001 >nul
REM Only for finding ffmpeg.exe; does not change any encode settings below.
set "FFMPEG=C:\software\ffmpeg\bin\ffmpeg.exe"
if not exist "%FFMPEG%" set "FFMPEG=%~dp0ffmpeg.exe"
if not exist "%FFMPEG%" (
    echo [ERROR] ffmpeg not found. Set FFMPEG path at top of this BAT or put ffmpeg.exe here.
    pause
    exit /b 1
)

REM ==========================================
REM 1. 基础配置
REM ==========================================
set "OUT_DIR=%~dp0"
set MAX_JOBS=2

if "%~1"=="" (
    echo [提示] 请直接将包含视频的文件或文件夹拖动到此 .bat 文件的【图标】上！
    timeout /t 3 >nul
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

for %%S in ("%FILE_DIR%%FILE_NAME%*sc*.srt do set "SUB_FILE=%%~fS"

if not defined SUB_FILE (
    for %%S in ("%FILE_DIR%%FILE_NAME%*sc*.srt") do set "SUB_FILE=%%~fS"
)

if not defined SUB_FILE (
    if exist "%FILE_DIR%%FILE_NAME%.srt" set "SUB_FILE=%FILE_DIR%%FILE_NAME%.srt"
    if exist "%FILE_DIR%%FILE_NAME%.srt" set "SUB_FILE=%FILE_DIR%%FILE_NAME%.srt"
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
for /f %%A in ('tasklist ^| %SystemRoot%\System32\find.exe /c /i "ffmpeg.exe"') do set ACTIVE=%%A
if %ACTIVE% GEQ %MAX_JOBS% (
    timeout /t 2 /nobreak >nul
    goto WAIT_SLOT
)

echo [开始处理] "%FILE_NAME%"

REM 启动转码 
start "正在转码: %FILE_NAME%" ffmpeg -y -stats -stats_period 1 ^
  -i "%FILE_IN%" ^
  -sws_dither ed ^
  -vf "crop='min(iw,ih*400/240)':ih,subtitles='%SUB_ESC%',format=yuv420p16le,zscale=w=-2:h=240:m=bt709:min=bt709:filter=spline36,format=yuv420p"^
  -c:v libx264 -preset slow  -crf 16 -profile:v high -level 3.0 -fps_mode cfr ^
  -x264-params "aq-mode=3:aq-strength=1.2:qcomp=0.65:ref=4:bframes=4:no-fast-pskip=1" ^
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 ^
  -c:a aac -b:a 128k -ac 2 -ar 48000 ^
 "%FILE_OUT%" || pause


exit /b