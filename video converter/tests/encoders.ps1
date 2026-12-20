# Both H.264 encoders, every advanced option, edited commands, and how true the preview is. Run odd.ps1 first, it makes the sources.
param([string]$Work = "$env:TEMP\topos_enc_test", [string]$Src = "$env:TEMP\topos_odd_test", [string]$Bin = (Join-Path (Split-Path $PSScriptRoot) 'dist'))
$ff = "$Bin\ffmpeg.exe"; $root = Split-Path $PSScriptRoot
Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue; New-Item -ItemType Directory "$Work\out" | Out-Null
& "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe" /nologo /codepage:65001 /r:System.Drawing.dll /out:"$Work\CoreTest.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$PSScriptRoot\CoreTest.cs"; if ($LASTEXITCODE) { exit 1 }
[IO.File]::WriteAllText("$Work\s.srt", "1`r`n00:00:07,000 --> 00:00:09,000`r`nseven to nine`r`n`r`n2`r`n00:00:09,000 --> 00:00:12,000`r`nnine to twelve`r`n")
foreach ($p in @('a half.mkv','film.mkv'), @('o interlaced.ts','ts.ts'), @('l 2d portrait.mp4','narrow.mp4'), @('f tb half.mkv','tb.mkv'), @('h 2d.mkv','flat.mkv')) { Copy-Item "$Src\$($p[0])" "$Work\$($p[1])" }
& $ff -v error -y -i "$Src\o interlaced.ts" -map 0 -c:a copy -c:v libx264 -preset ultrafast -crf 20 -g 50 -flags +ildct+ilme "$Work\ts.ts" # keyframes as far apart as in a broadcast
foreach ($n in 'film','ts') { Copy-Item "$Work\s.srt" "$Work\$n.srt" }
function T($file, [string[]]$opt) {
  "--- $file  $opt"
  $r = @(& "$Work\CoreTest.exe" $ff "$Work\$file" "$Work\out" 0 burn_external=1 @opt)
  $r | Where-Object { $_ -notmatch '^\d+x\d+ sar' } | ForEach-Object { "  $_" }
  $n = [regex]::Match(($r -join "`n"), 'OK (.*?\.mkv)').Groups[1].Value
  if (-not $n) { return }
  $i = & $ff -hide_banner -i "$Work\out\$n" 2>&1 | Out-String
  '  ' + [regex]::Match($i, 'Video: .*').Value.Trim() + '  ' + [math]::Round((Get-Item "$Work\out\$n").Length / 1MB, 2) + ' MB'
  $b = "$Work\out\" + $n.Substring(0, $n.Length - 4)
  if (Test-Path "${b}_preview.png") {
    foreach ($q in @('glance','raw'), @('glance','preview'), @('result','preview')) {
      $o = & $ff -hide_banner -i "${b}_$($q[0]).png" -i "${b}_$($q[1]).png" -lavfi '[0:v]format=gbrp[a];[1:v]format=gbrp[b];[a][b]psnr' -f null - 2>&1 | Out-String
      "  $($q[0]) / $($q[1]): " + [regex]::Match($o, 'average:\S+').Value
    }
  }
}
T 'film.mkv' 'check=1','preview=8','show=1'
T 'film.mkv' 'encoder=Nvidia','preview=9.5'
foreach ($t in 0,0.03,0.3,5.02,13.37,23.9) { T 'film.mkv' "preview=$t",'speed=veryfast' }
T 'film.mkv' 'preview=13.37','keyframe=1'
T 'film.mkv' 'preview=13.37','gpu_glance=1'
T 'flat.mkv' 'preview=17.77','encoder=Nvidia'
T 'tb.mkv' 'preview=3.33','fit=Pad','squeezed=1'
T 'ts.ts' 'preview=8'
T 'film.mkv' 'gpu_decode=0','codec=Mpeg2','preview=8'
T 'film.mkv' 'fine_scale=0','limit=10'
T 'film.mkv' 'fine_scale=0','squeezed=1','fit=Pad','limit=10'
T 'film.mkv' 'tune=film','aq_mode=2','aq_strength=8','qcomp=70','refs=2','bframes=2','key_seconds=1','limit=10'
T 'film.mkv' 'encoder=Nvidia','nv_passes=0','nv_spatial=0','nv_temporal=0','bframes=0','refs=1','nv_preset=1','key_seconds=2','limit=10'
T 'film.mkv' 'encoder=Nvidia','nvenc_level=1','limit=10'
T 'film.mkv' 'encoder=Nvidia','nvenc_level=2','limit=10'
T 'narrow.mp4' 'encoder=Nvidia','limit=10'
# the user's own script, pasted as it is
[IO.File]::WriteAllText("$Work\bat.txt", ([regex]::Match([IO.File]::ReadAllText((Get-Item "$root\release-bat\*1.4.bat").FullName), '(?s)\r?\n(ffmpeg -nostdin.*?"%FILE_OUT%")').Groups[1].Value))
T 'film.mkv' "custom=$Work\bat.txt",'preview=8'
T 'flat.mkv' "custom=$Work\bat.txt",'preview=8'
# written for the side-by-side film, only the quality changed, then used for other films
$c = (& "$Work\CoreTest.exe" $ff "$Work\film.mkv" "$Work\out" 0 show=1 limit=1) -join "`n"
[IO.File]::WriteAllText("$Work\mine.txt", ([regex]::Match($c, '(?s)ffmpeg.*?"\{output\}"').Value.Replace('-crf 16', '-crf 30') -replace ' -t 1(?=\s)', ''))
foreach ($f in 'film.mkv','tb.mkv','flat.mkv') { T $f "custom=$Work\mine.txt","based=$Work\film.mkv" }
# errors are reported, nothing is left behind
[IO.File]::WriteAllText("$Work\bad.txt", 'ffmpeg -i "{input}" -c:v nonsense "{output}"')
(T 'film.mkv' "custom=$Work\bad.txt") | Select-Object -First 2
"left over: $(@(Get-ChildItem "$Work\out\*.part").Count)"
