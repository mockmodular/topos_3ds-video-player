# Encodes with every preset and option, prints what came out. Run compare.ps1 first, it makes the sources.
param([string]$Work = "$env:TEMP\topos_converter_test", [string]$Bin = 'C:\software\ffmpeg\bin')
$ff = "$Bin\ffmpeg.exe"; $out = "$Work\opt"
Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory $out | Out-Null
[IO.File]::WriteAllText("$Work\s.srt", "1`r`n00:00:00,100 --> 00:00:01,500`r`nhello`r`n")
& $ff -v error -y -i "$Work\half 1080 & (film).mkv" -i "$Work\s.srt" -i "$Work\s.srt" -map 0 -map 0:a -map 1 -map 2 -c copy -c:s:0 ass -c:s:1 srt "$Work\subs.mkv"
& $ff -v error -y -i "$Work\half 1080 & (film).mkv" -i "$Work\s.srt" -map 0 -map 1 -c copy -c:s mov_text "$Work\subs.mp4"
& $ff -v error -y -f lavfi -i "testsrc2=s=1920x1080:r=60000/1001:d=2" -c:v libx264 -preset ultrafast "$Work\noaudio60.mkv"
& $ff -v error -y -f lavfi -i "testsrc2=s=1920x2160:r=24:d=1" -c:v libx264 -preset ultrafast "$Work\full_tb.mkv"
function T($file, [string[]]$opt) {
  "--- $file  $opt"
  $r = & "$Work\CoreTest.exe" $ff "$Work\$file" $out @opt
  $r | Select-Object -First 2
  $n = [regex]::Match($r[1], 'OK (.*\.mkv)').Groups[1].Value
  if ($n) { & "$Bin\ffprobe.exe" -v error -count_packets -show_entries stream=codec_name,profile,width,height,sample_aspect_ratio,r_frame_rate,nb_read_packets,bit_rate -of compact=p=0:nk=1 "$out\$n" }
}
$sbs = 'kind=Stereo'
T 'half 1080 & (film).mkv' '1',$sbs
T 'half 1080 & (film).mkv' '1',$sbs,'fps=20'
T 'half 1080 & (film).mkv' '1',$sbs,'squeezed=1','audio_mp2=0','audio_kbps=128'
T 'half 1080 & (film).mkv' '0','kind=Flat'
T 'half 1080 & (film).mkv' '0','kind=Flat','pixels=Stretched'
T 'full_scope.mkv' '0',$sbs,'fit=Pad'
T 'full_scope.mkv' '1',$sbs,'squeezed=1','fit=Pad'
T 'half 1080 & (film).mkv' '0',$sbs,'arrange=TopBottom'
T 'full_tb.mkv' '0',$sbs,'arrange=TopBottom','fit=Pad'
T 'noaudio60.mkv' '0',$sbs,'fps=30'
T 'noaudio60.mkv' '0',$sbs,'fps=24000/1001','limit=1'
T 'subs.mkv' '0',$sbs,'keep_subtitles=1'
T 'subs.mp4' '0',$sbs,'keep_subtitles=1','tracks=First'
T 'subs.mkv' '0',$sbs,'tracks=None','keep_subtitles=0'
