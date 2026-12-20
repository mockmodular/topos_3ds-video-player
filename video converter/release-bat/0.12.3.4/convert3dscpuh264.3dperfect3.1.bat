@echo off
chcp 65001 >nul
set "FFMPEG=C:\software\ffmpeg\bin\ffmpeg.exe"
if not exist "%FFMPEG%" set "FFMPEG=%~dp0ffmpeg.exe"
if not exist "%FFMPEG%" (
    echo [ERROR] ffmpeg not found. Set FFMPEG path at top of this BAT or put ffmpeg.exe here.
    pause
    exit /b 1
)
cd /d "%~dp0"
title Video to MKV Converter
color 0A
echo ============================================
echo     Drag video file here, press Enter
echo     Output: same folder as this BAT
echo     Type q to quit
echo ============================================
echo.
:loop
echo --------------------------------------------
set "input="
set /p "input=Drag file here + Enter: "
if /i "%input%"=="q" goto :eof
if "%input%"=="" goto loop
set "input=%input:"=%"
if not exist "%input%" (
    echo [ERROR] File not found: "%input%"
    echo.
    goto loop
)
for %%F in ("%input%") do set "filename=%%~nF"
set "FILE_IN=%input%"
set "FILE_OUT=%~dp0%filename%_h264.mkv"
echo.
echo [START] "%FILE_IN%"
echo [OUT]   "%FILE_OUT%"
echo.
call :build_video_filter
if exist "%FILE_OUT%" del /f /q "%FILE_OUT%"
"%FFMPEG%" -y -stats -stats_period 1 -i "%FILE_IN%" -filter_complex "%VIDEO_FILTER%" -map "[V]" -map "0:a?" -c:v libx264 -preset slow -crf 16 -profile:v high -level 3.1 -fps_mode cfr -x264-params "aq-mode=3:aq-strength=1.0:qcomp=0.65:ref=4:bframes=4:no-fast-pskip=1" -color_primaries bt709 -color_trc bt709 -colorspace bt709 -metadata:s:v:0 stereo_mode=mono -c:a aac -b:a 128k -ac 2 -ar 48000 "%FILE_OUT%"
if %errorlevel%==0 (
    echo.
    echo [DONE] Success!
) else (
    echo.
    echo [FAIL] Check file or ffmpeg installation
)
echo.
goto loop

:build_video_filter
set "SOURCE_WIDTH=0"
set "SOURCE_HEIGHT=0"
set "SOURCE_FORMAT="
set "SOURCE_MATRIX=unknown"
set "SOURCE_PRIMARIES=unknown"
set "SOURCE_TRANSFER=unknown"

rem Read the first frame's tags using the configured FFmpeg.
set "VIDEO_PROBE=%TEMP%\sbs709-%RANDOM%-%RANDOM%.log"
"%FFMPEG%" -hide_banner -nostats -loglevel info -i "%FILE_IN%" -map 0:v:0 -an -sn -dn -vf showinfo=checksum=0 -frames:v 1 -f null NUL 2>"%VIDEO_PROBE%"
for /f "usebackq tokens=1,4,*" %%A in ("%VIDEO_PROBE%") do if "%%A"=="[Parsed_showinfo_0" (
    if "%%B"=="n:" for %%D in (%%C) do for /f "tokens=1,2 delims=:" %%E in ("%%D") do (
        if "%%E"=="fmt" set "SOURCE_FORMAT=%%F"
        if "%%E"=="s" for /f "tokens=1,2 delims=x" %%G in ("%%F") do (
            set "SOURCE_WIDTH=%%G"
            set "SOURCE_HEIGHT=%%H"
        )
    )
    for /f "tokens=1-8 delims=: " %%D in ("%%B %%C") do if "%%D"=="color_range" (
        set "SOURCE_MATRIX=%%G"
        set "SOURCE_PRIMARIES=%%I"
        set "SOURCE_TRANSFER=%%K"
    )
)
del /q "%VIDEO_PROBE%" >nul 2>&1

rem Start with a conventional SDR guess based on the frame size.
call :source_defaults bt709 bt709 bt709
if %SOURCE_WIDTH% LEQ 960 if %SOURCE_HEIGHT% GTR 0 if %SOURCE_HEIGHT% LEQ 576 call :source_defaults smpte170m smpte170m smpte170m
if %SOURCE_WIDTH% LEQ 960 if %SOURCE_HEIGHT% GEQ 560 if %SOURCE_HEIGHT% LEQ 576 call :source_defaults bt470bg bt470bg smpte170m

rem An existing matrix or set of primaries is a better clue than frame size.
set "SOURCE_FAMILY=%SOURCE_MATRIX%"
if /i "%SOURCE_FAMILY%"=="unknown" set "SOURCE_FAMILY=%SOURCE_PRIMARIES%"
if /i "%SOURCE_FAMILY%"=="bt709" call :source_defaults bt709 bt709 bt709
if /i "%SOURCE_FAMILY%"=="smpte170m" call :source_defaults smpte170m smpte170m smpte170m
if /i "%SOURCE_FAMILY%"=="bt470bg" call :source_defaults bt470bg bt470bg smpte170m
if /i "%SOURCE_FAMILY%"=="bt2020nc" set "SOURCE_FAMILY=bt2020"
if /i "%SOURCE_FAMILY%"=="bt2020c" set "SOURCE_FAMILY=bt2020"
if /i "%SOURCE_FAMILY%"=="bt2020" call :source_defaults bt2020nc bt2020 bt2020-10
set "HDR_SOURCE="
if /i "%SOURCE_TRANSFER%"=="smpte2084" set "HDR_SOURCE=1"
if /i "%SOURCE_TRANSFER%"=="arib-std-b67" set "HDR_SOURCE=1"
if defined HDR_SOURCE call :source_defaults bt2020nc bt2020 %SOURCE_TRANSFER%

set "SOURCE_RGB="
if /i "%SOURCE_MATRIX%"=="gbr" set "SOURCE_RGB=1"
for %%P in (rgb bgr gbr arg abg) do if /i "%SOURCE_FORMAT:~0,3%"=="%%P" set "SOURCE_RGB=1"
if defined SOURCE_RGB if not defined HDR_SOURCE call :source_defaults gbr bt709 iec61966-2-1
if defined SOURCE_RGB set "ASSUME_MATRIX=gbr"

if /i not "%SOURCE_MATRIX%"=="unknown" set "ASSUME_MATRIX=auto"
if /i not "%SOURCE_PRIMARIES%"=="unknown" set "ASSUME_PRIMARIES=auto"
if /i not "%SOURCE_TRANSFER%"=="unknown" set "ASSUME_TRANSFER=auto"
set "SOURCE_COLOR=setparams=colorspace=%ASSUME_MATRIX%:color_primaries=%ASSUME_PRIMARIES%:color_trc=%ASSUME_TRANSFER%"

rem Use the packed display aspect to distinguish common Half-SBS and Full-SBS.
set "INPUT_SAR=if(gt(sar\,0)\,sar\,1)"
set "EYE_SAR=%INPUT_SAR%*if(lt(a*%INPUT_SAR%\,5/2)\,2\,1)"

rem Keep each eye proportional at 240 pixels high, up to 400 pixels wide.
set "EYE_CROP=crop=min(iw\,ih*5/3/sar):ih"
set "EYE_SIZE=w=2*max(1\,round(min(400\,240*iw*sar/ih)/2)):h=240:filter=spline36"
set "OUTPUT_COLOR=m=bt709:p=bt709:t=bt709:r=limited:dither=error_diffusion"
set "EYE=%EYE_CROP%,zscale=%EYE_SIZE%:%OUTPUT_COLOR%,format=yuv420p,setsar=1"
if defined HDR_SOURCE set "EYE=%EYE_CROP%,zscale=%EYE_SIZE%:t=linear:npl=100,format=gbrpf32le,tonemap=tonemap=mobius,zscale=%OUTPUT_COLOR%,format=yuv420p,setsar=1"

set "HALF_SIZE=trunc(iw/2/hsub)*hsub:trunc(ih/vsub)*vsub"
set "VIDEO_FILTER=[0:v]%SOURCE_COLOR%,setsar=sar=%EYE_SAR%:max=10000,split[L][R];[L]crop=%HALF_SIZE%:0:0,%EYE%[Lo];[R]crop=%HALF_SIZE%:iw-ow:0,%EYE%[Ro];[Lo][Ro]hstack,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709[V]"
exit /b

:source_defaults
set "ASSUME_MATRIX=%~1"
set "ASSUME_PRIMARIES=%~2"
set "ASSUME_TRANSFER=%~3"
exit /b
