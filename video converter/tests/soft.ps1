# External subtitles as a track or as a file next to the video. Run odd.ps1 first, it makes the sources.
param([string]$Work = "$env:TEMP\topos_soft_test", [string]$Src = "$env:TEMP\topos_odd_test", [string]$Bin = (Join-Path (Split-Path $PSScriptRoot) 'dist'))
$ff = "$Bin\ffmpeg.exe"; $root = Split-Path $PSScriptRoot; $utf8 = New-Object Text.UTF8Encoding $false
Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory "$Work\out" | Out-Null
& "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe" /nologo /codepage:65001 /r:System.Drawing.dll /out:"$Work\CoreTest.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$PSScriptRoot\CoreTest.cs"; if ($LASTEXITCODE) { exit 1 }
# No numbers, blank lines inside a text, first line late: ffmpeg alone would trip over this.
$zh = "00:00:05,250 --> 00:00:07,000`r`n你们到底在说什么？`r`n`r`n我不知道`r`n`r`n3`r`n00:00:09,500 --> 00:00:11,000`r`n走吧`r`n"
$tw = "1`r`n00:00:05,250 --> 00:00:07,000`r`n你們到底在說什麼？我們還沒開始學習這個東西`r`n`r`n2`r`n00:00:09,500 --> 00:00:11,000`r`n他們說的對，讓我來`r`n"
$en = "1`r`n00:00:05,250 --> 00:00:07,000`r`nWhat are you talking about, and who is the other one?`r`n"
$ass = "[Script Info]`r`nScriptType: v4.00+`r`n`r`n[V4+ Styles]`r`nFormat: Name, Fontname, Fontsize`r`nStyle: Main,Arial,40`r`n`r`n[Events]`r`nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text`r`nDialogue: 0,0:00:05.25,0:00:07.00,Main,,0,0,0,,{\pos(5,5)}特效字幕，带逗号`r`n"
$inner = "$Work\inner.srt"; [IO.File]::WriteAllText($inner, "1`n00:00:05,000 --> 00:00:08,000`nINNER`n`n", $utf8)
& $ff -v error -y -i "$Src\a half.mkv" -i $inner -map 0 -map 1 -map 1 -c copy -c:s srt -metadata:s:s:0 language=chi -metadata:s:s:1 language=eng "$Work\with tracks.mkv"
function T($case, $source, $file, $bytes, [string[]]$opt) {
  "--- $case  $opt"
  Copy-Item $source "$Work\$case.mkv" -ErrorAction SilentlyContinue
  if ($file) { [IO.File]::WriteAllBytes("$Work\$file", $bytes) }
  $r = @(& "$Work\CoreTest.exe" $ff "$Work\$case.mkv" "$Work\out" 0 speed=ultrafast limit=14 @opt); $r | Where-Object { $_ -match '^(OK|FAILED|ROUND)' } | ForEach-Object { "  $_" }
  $n = [regex]::Match(($r -join "`n"), 'OK (.*?)\.mkv').Groups[1].Value
  if (-not $n) { return }
  (& $ff -hide_banner -i "$Work\out\$n.mkv" 2>&1 | Out-String) -split "`n" | Where-Object { $_ -match 'Subtitle:' } | ForEach-Object { '  ' + $_.Trim() }
  if ((& $ff -hide_banner -i "$Work\out\$n.mkv" 2>&1 | Out-String) -match 'Subtitle:') {
    & $ff -v error -y -i "$Work\out\$n.mkv" -map 0:s:0 "$Work\out\$n.track.txt.srt"; '  track: ' + ([IO.File]::ReadAllText("$Work\out\$n.track.txt.srt") -replace '\s+', ' ')
  }
  Get-ChildItem "$Work\out" | Where-Object { $_.Name -like "$n.*" -and $_.Extension -ne '.mkv' -and $_.Name -notlike '*.track.*' } | ForEach-Object { "  beside: $($_.Name)" }
}
$half = "$Src\a half.mkv"; $gb = [Text.Encoding]::GetEncoding(54936); $big5 = [Text.Encoding]::GetEncoding(950)
T 'beside gbk' $half 'beside gbk.srt' $gb.GetBytes($zh)
T 'beside big5' $half 'beside big5.cht.srt' $big5.GetBytes($tw)
T 'beside ass' $half 'beside ass.ass' ([Text.Encoding]::Unicode.GetPreamble() + [Text.Encoding]::Unicode.GetBytes($ass))
T 'beside tracks' "$Work\with tracks.mkv" 'beside tracks.srt' $utf8.GetBytes($zh)
T 'beside gbk' $half
T 'none' $half
T 'none' $half $null $null 'embed_external=1','burn_external=1'
T 'embed' $half 'embed.srt' $gb.GetBytes($zh) 'embed_external=1'
T 'embed ass' $half 'embed ass.ass' $utf8.GetBytes($ass) 'embed_external=1'
T 'embed en' $half 'embed en.srt' $utf8.GetBytes($en) 'embed_external=1'
T 'embed tracks' "$Work\with tracks.mkv" 'embed tracks.srt' $utf8.GetBytes($zh) 'embed_external=1'
T 'embed tracks' "$Work\with tracks.mkv" $null $null 'embed_external=1','keep_subtitles=0'
T 'embed tracks' "$Work\with tracks.mkv" $null $null 'embed_external=1','burn_external=1'
T 'embed tracks' "$Work\with tracks.mkv" $null $null 'embed_external=1','codec=Mpeg2'
T 'embed tracks' "$Work\with tracks.mkv" $null $null 'embed_external=1','break=1'
T 'burn' $half 'burn.srt' $utf8.GetBytes($zh) 'burn_external=1'
# An edited command written for a film with subtitles, used on others.
$show = & "$Work\CoreTest.exe" $ff "$Work\embed.mkv" "$Work\out" 0 speed=ultrafast limit=14 embed_external=1 show=1 | Out-String
[IO.File]::WriteAllText("$Work\mine.txt", ([regex]::Match($show, '(?s)ffmpeg .*?"\{output\}"').Value -replace '-crf 16', '-crf 30'), $utf8)
foreach ($c in 'embed', 'embed ass', 'none', 'embed tracks') { T $c $half $null $null 'embed_external=1',"custom=$Work\mine.txt","based=$Work\embed.mkv" }
T 'none' $half $null $null 'embed_external=1',"custom=$Work\mine.txt"
# A command that draws subtitles does so whatever the settings say.
$show = & "$Work\CoreTest.exe" $ff "$Work\burn.mkv" "$Work\out" 0 speed=ultrafast limit=14 burn_external=1 show=1 | Out-String
[IO.File]::WriteAllText("$Work\draw.txt", [regex]::Match($show, '(?s)ffmpeg .*?"\{output\}"').Value, $utf8)
T 'burn' $half $null $null "custom=$Work\draw.txt"
$sums = 'burn_h264_test', 'burn_custom', 'none_h264_test' | ForEach-Object { & $ff -v error -i "$Work\out\$_.mkv" -map 0:v -f md5 - }
"  drawn by the edited command too: $($sums[0] -eq $sums[1]), differs from a film without: $($sums[0] -ne $sums[2])"
"left over: $(@(Get-ChildItem "$Work\out" -Filter *.part).Count)"
