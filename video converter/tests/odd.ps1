# Films that are tagged wrongly, oddly shaped or damaged, all cut from the 3D trailer. Prints how each one was read.
param([string]$Work = "$env:TEMP\topos_odd_test", [string]$Bin = 'C:\software\ffmpeg\bin')
$ff = "$Bin\ffmpeg.exe"; $root = Split-Path $PSScriptRoot; $film = Join-Path (Split-Path $root) 'AvatarFireAsh_trailter_h264.mkv'
Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory "$Work\out" | Out-Null
$csc = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe"
foreach ($t in 'CoreTest','SubtitleTest') { & $csc /nologo /codepage:65001 /r:System.Drawing.dll /out:"$Work\$t.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$PSScriptRoot\$t.cs"; if ($LASTEXITCODE) { exit 1 } }
& "$Work\SubtitleTest.exe" $Work
function Make($name, $graph, [string[]]$opt) {
  & $ff -v error -nostdin -y -ss 50 -t 24 -i $film -filter_complex "[0:v]$(if ($graph -match 'setsar|setfield') { $graph } else { "$graph,setsar=1" })[v]" -map '[v]' -map 0:a -c:a aac -c:v libx264 -preset ultrafast -crf 20 @opt "$Work\$name"
  if ($LASTEXITCODE) { "could not make $name" }
}
$left = 'crop=400:240:0:0'
$tb = 'split[a][b];[a]crop=400:240:0:0[l];[b]crop=400:240:400:0[r];[l][r]vstack'
Make 'a half.mkv' 'scale=1920:1080'
Make 'b full.mkv' 'scale=2560:720'
Make 'c half, sar 2.mkv' 'scale=1920:1080,setsar=2'
Make 'd half scope 2.76.mkv' 'scale=1920:696'
Make 'e half scope 2.76 HSBS.mkv' 'scale=1920:696'
Make 'f tb half.mkv' "$tb,scale=1280:720"
Make 'g tb full.mkv' "$tb,scale=1280:1440"
Make 'h 2d.mkv' "$left,scale=1280:720"
Make 'i 2d 3D printing.mkv' "$left,scale=1280:720"
Make 'j 2d scope with bars.mkv' "$left,crop=400:167,scale=1280:534,pad=1280:720:0:93"
Make 'k 2d pillarbox.mkv' "$left,crop=320:240,scale=960:720,pad=1280:720:160:0"
Make 'l 2d portrait.mp4' "$left,crop=135:240,scale=540:960"
Make 'm dvd.mkv' "$left,scale=720:576,setsar=64/45"
Make 'n dim 3d.mkv' "scale=1280:720,eq=brightness=-0.35:contrast=0.5"
Make 'o interlaced.ts' "scale=1920:1080,fps=50,tinterlace=interleave_top,setfield=tff" @('-flags','+ilme+ildct','-x264-params','tff=1')
Make 'p odd rate.mkv' "scale=1280:720,fps=19.3"
Make 'q 120 fps.mp4' "$left,scale=640:360,fps=120"
& $ff -v error -y -i "$Work\a half.mkv" -c copy -metadata:s:v stereo_mode=right_left "$Work\r right eye first.mkv"
& $ff -v error -y -ss 0 -t 12 -i "$Work\h 2d.mkv" -c copy -metadata:s:v:0 stereo_mode=mono "$Work\s tagged mono.mkv"
& $ff -v error -y -f lavfi -i 'color=black:s=1920x1080:r=24:d=24' -c:v libx264 -preset ultrafast "$Work\t black HSBS.mkv"
& $ff -v error -y -i "$Work\a half.mkv" -c copy -bsf:v 'h264_metadata=matrix_coefficients=8:transfer_characteristics=9:colour_primaries=10' "$Work\u strange colours.mkv"
$b = [IO.File]::ReadAllBytes("$Work\a half.mkv"); $n = [int]($b.Length * 0.6); $c = New-Object byte[] $n; [Array]::Copy($b, $c, $n); [IO.File]::WriteAllBytes("$Work\v cut off.mkv", $c)
& $ff -v error -y -t 24 -i "$Work\h 2d.mkv" -c copy -an "$Work\w silent.mkv"
foreach ($f in Get-ChildItem "$Work\*.mkv","$Work\*.mp4","$Work\*.ts" | Sort-Object Name) {
  "--- $($f.Name)"
  foreach ($preset in 0, 1) {
    $r = & "$Work\CoreTest.exe" $ff $f.FullName "$Work\out" $preset speed=veryfast
    if ($preset -eq 0) { $r[0] }
    "  $($r[1])  " + ((& "$Bin\ffprobe.exe" -v error -show_entries stream=codec_name,width,height,sample_aspect_ratio,r_frame_rate -show_entries format=duration -of compact=p=0:nk=1 ("$Work\out\" + [regex]::Match($r[1], 'OK (.*?\.mkv)').Groups[1].Value)) -join '  ')
  }
}
