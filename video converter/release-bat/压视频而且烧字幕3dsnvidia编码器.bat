@echo off
chcp 65001 >nul

:: ==========================================
:: 1. 基础配置
:: ==========================================
:: 【修改点】设置输出目录为 bat 文件自身所在的路径 (%~dp0 自动包含末尾的 \)
set "OUT_DIR=%~dp0"

:: 并发数设置 (由于是N卡NVENC硬件加速，若遇到闪退请将 8 降为 3 或 4)
set MAX_JOBS=8

:: 判断是否拖入了文件
if "%~1"=="" (
    echo [提示] 请直接将包含视频的文件或文件夹拖动到此 .bat 文件的【图标】上！
    pause
    exit /b
)

:: ==========================================
:: 2. 解析拖入的内容 (支持文件和文件夹混合)
:: ==========================================
:PARSE_LOOP
if "%~1"=="" goto FINISH

:: 判断是不是文件夹 (末尾加\如果存在即为文件夹)
if exist "%~1\" (
    echo [扫描文件夹] "%~1"
    :: 扫描常见的视频格式：mkv, mp4
    for /r "%~1" %%F in (*.mkv *.mp4) do (
        call :DO_ENCODE "%%~fF"
    )
) else (
    :: 判断后缀是不是视频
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

:: ==========================================
:: 3. 转码与排队控制模块 (包含字幕自动匹配)
:: ==========================================
:DO_ENCODE
set "FILE_IN=%~1"
set "FILE_DIR=%~dp1"
set "FILE_NAME=%~n1"

:: 自动寻找视频原目录下的同名 .ass 字幕文件
set "SUB_FILE=%FILE_DIR%%FILE_NAME%.ass"



:: 如果还是找不到字幕，跳过该视频（防止报错）
if not exist "%SUB_FILE%" (
    echo [警告] 找不到对应的字幕文件，已跳过: "%FILE_NAME%"
    exit /b
)

:: 【核心：处理字幕路径转义】(FFmpeg烧录字幕需要把 \ 换成 /，且冒号 : 加 \ 转义)
set "SUB_ESC=%SUB_FILE:\=/%"
set "SUB_ESC=%SUB_ESC::=\:%"

:: 设定输出文件名：保存在 bat 所在目录 (%OUT_DIR%) 下
set "FILE_OUT=%OUT_DIR%%FILE_NAME%.mkv"

:: 防重复：如果已经转过了，直接跳过
if exist "%FILE_OUT%" (
    echo [跳过] 已经存在: "%FILE_OUT%"
    exit /b
)

:WAIT_SLOT
:: 检查当前有几个 ffmpeg 在运行
set ACTIVE=0
for /f %%A in ('tasklist ^| find /c /i "ffmpeg.exe"') do set ACTIVE=%%A

:: 如果达到或超过最大并发数，挂起等待 2 秒后重试
if %ACTIVE% GEQ %MAX_JOBS% (
    timeout /t 2 /nobreak >nul
    goto WAIT_SLOT
)

echo [开始处理] "%FILE_NAME%"

:: 启动转码 (RTX 4080 NVENC 极限画质版)
ffmpeg -nostdin -y -stats -stats_period 1 ^
  -i "%FILE_IN%" ^
  -vf "format=yuv420p16le,crop='min(iw,ih*400/240)':ih,scale=-2:240:flags=spline,format=yuv420p,subtitles='%SUB_ESC%'" ^
  -c:v h264_nvenc -preset p7 -tune hq -rc vbr -cq 16 ^
  -profile:v high -level:v 3.1 -maxrate 5M -bufsize 10M -fps_mode cfr ^
  -multipass 2 -rc-lookahead 32 -spatial-aq 1 -temporal-aq 1 -aq-strength 12 -bf 4 ^
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 ^
  -c:a aac -b:a 192k -ac 2 -ar 48000 ^
  "%FILE_OUT%"

:: 加上 pause，如果报错页面会停住，方便你查看具体错误信息
pause
exit /b