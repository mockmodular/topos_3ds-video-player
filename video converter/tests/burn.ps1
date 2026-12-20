# Burnt-in subtitles: one picture per case in <Work>. Run odd.ps1 first, it makes the sources.
param([string]$Work = "$env:TEMP\topos_burn_test", [string]$Src = "$env:TEMP\topos_odd_test", [string]$Bin = (Join-Path (Split-Path $PSScriptRoot) 'dist'))
$ff = "$Bin\ffmpeg.exe"; $root = Split-Path $PSScriptRoot
Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory "$Work\out" | Out-Null
$csc = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe"
& $csc /nologo /codepage:65001 /r:System.Drawing.dll /out:"$Work\CoreTest.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$PSScriptRoot\CoreTest.cs"; if ($LASTEXITCODE) { exit 1 }
$srt = "1`r`n00:00:00,500 --> 00:00:04,000`r`n<i>你们到底在说什么？</i>`r`n<font color=#ffcc00>What are you talking about?</font>`r`n`r`n2`r`n00:00:04,500 --> 00:00:08,000`r`n这是一条特别特别长的字幕，用来看看在只有四百像素宽的屏幕上会不会自动换行而不是跑到外面去`r`n"
$ass = "[Script Info]`r`nScriptType: v4.00+`r`nPlayResX: 1920`r`nPlayResY: 1080`r`n`r`n[V4+ Styles]`r`nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding`r`nStyle: Main,Microsoft YaHei,84,&H0000E5FF,&H0000E5FF,&H00602000,&H80000000,-1,0,0,0,100,100,0,0,1,5,3,2,60,60,50,1`r`n`r`n[Events]`r`nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text`r`nDialogue: 0,0:00:00.50,0:00:08.00,Main,,0,0,0,,带特效的字幕`r`nDialogue: 0,0:00:00.50,0:00:08.00,Main,,0,0,0,,{\pos(500,260)\frz20\c&H3030FF&\fs110}招牌 SIGN`r`n"
$gb = [Text.Encoding]::GetEncoding(54936)
function T($case, $source, $ext, $at, [string[]]$opt) {
  $film = "$Work\$case" + [IO.Path]::GetExtension($source)
  Copy-Item "$Src\$source" $film
  if ($ext -eq 'srt') { [IO.File]::WriteAllBytes("$Work\$case.srt", $gb.GetBytes($srt)) }
  if ($ext -eq 'ass') { [IO.File]::WriteAllText("$Work\$case.ass", $ass, [Text.Encoding]::Unicode) }
  $r = & "$Work\CoreTest.exe" $ff $film "$Work\out" 0 speed=veryfast limit=9 burn_external=1 @opt
  "$case  $opt`n   $($r[1])"
  & $ff -v error -y -ss $at -i ("$Work\out\" + [regex]::Match($r[1], 'OK (.*?\.mkv)').Groups[1].Value) -frames:v 1 -update 1 "$Work\$case.png"
}
T '01 srt' 'a half.mkv' srt 2
T '02 srt wraps' 'a half.mkv' srt 6
T '03 srt plain' 'a half.mkv' srt 2 'effects=0'
T '04 ass' 'a half.mkv' ass 2
T '05 ass plain' 'a half.mkv' ass 2 'effects=0'
T '06 2d' 'h 2d.mkv' srt 2
T '07 2d pad' 'j 2d scope with bars.mkv' srt 2 'fit=Pad'
T '08 squeezed' 'a half.mkv' srt 2 'squeezed=1'
T '09 tb large' 'f tb half.mkv' srt 2 'text_size=21'
T '10 off' 'a half.mkv' srt 2 'burn_external=0'
T '11 second try' 'a half.mkv' srt 2 'break=1'
foreach ($d in -8, -1, 0, 1, 12) { T "depth $d" 't black HSBS.mkv' srt 2 'effects=0','kind=Stereo',"depth=$d" }
T 'depth 3 swapped' 't black HSBS.mkv' srt 2 'effects=0','kind=Stereo','depth=3','swap=1'
T 'depth 3 2d' 't black HSBS.mkv' srt 2 'effects=0','depth=3','kind=Flat'
