# Encodes the same sources with the released 3.1 script and with the converter core, then compares decoded frames.
param([string]$Work = "$env:TEMP\topos_converter_test", [string]$Ffmpeg = 'C:\software\ffmpeg\bin\ffmpeg.exe')
$root = Split-Path $PSScriptRoot
Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory "$Work\bat","$Work\app" | Out-Null
$csc = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe"
& $csc /nologo /codepage:65001 /r:System.Drawing.dll /out:"$Work\CoreTest.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$PSScriptRoot\CoreTest.cs"
if ($LASTEXITCODE) { exit 1 }
# The test copy takes its file from the command line and stops after it. The encoding part is untouched.
$bat = [IO.File]::ReadAllText((Get-Item "$root\release-bat\0.12.3.4\*.bat").FullName)
$bat = $bat.Replace('set /p "input=Drag file here + Enter: "', 'set "input=%~1"').Replace('"%FFMPEG%" -', '"%FFMPEG%" -nostdin -')
$bat = $bat.Replace("goto loop`r`n`r`n:build", "exit /b`r`n`r`n:build")
[IO.File]::WriteAllText("$Work\bat\h264.bat", $bat)

function Make($name, $size, [string[]]$extra) {
  $a = @('-v','error','-y','-f','lavfi','-i',"testsrc2=s=${size}:r=24:d=2",'-f','lavfi','-i','sine=440:d=2') + $extra + @('-c:a','aac',"$Work\$name")
  & $Ffmpeg @a; if ($LASTEXITCODE) { "could not make $name" }
}
$x = @('-c:v','libx264','-preset','ultrafast','-pix_fmt','yuv420p')
Make 'half 1080 & (film).mkv' '1920x1080' $x
Make 'full_2160.mkv' '3840x1080' $x
Make 'full_scope.mkv' '3840x800' ($x + @('-vf','setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709'))
Make 'half_sd43.mkv' '720x576' ($x + @('-vf','setsar=16/15'))
Make 'half_sar2.mkv' '960x1080' ($x + @('-vf','setsar=2'))
Make 'hdr10.mkv' '3840x2160' @('-c:v','libx265','-preset','ultrafast','-x265-params','log-level=error','-pix_fmt','yuv420p10le','-vf','setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc')
Make 'odd.mkv' '1438x802' $x
Make 'rgb.mkv' '1280x720' @('-c:v','ffv1','-pix_fmt','bgr0')

function Hash($f) { (& $Ffmpeg -v error -i $f -map 0 -f streamhash -hash md5 - 2>&1) -join ' ' }
foreach ($f in Get-ChildItem "$Work\*.mkv") {
  $p = Start-Process "$Work\bat\h264.bat" "`"$($f.FullName)`"" -RedirectStandardOutput "$Work\bat\$($f.BaseName).log" -RedirectStandardError "$Work\bat\err.log" -WindowStyle Hidden -PassThru
  if (-not $p.WaitForExit(60000)) { $p.Kill(); "  bat timed out" }
  & "$Work\CoreTest.exe" $Ffmpeg $f.FullName "$Work\app" 0 kind=Stereo arrange=SideBySide | Select-Object -First 2
  $b = Hash "$Work\bat\$($f.BaseName)_h264.mkv"; $c = Hash "$Work\app\$($f.BaseName)_h264.mkv"
  if ($b -eq $c -and $b -match 'MD5=') { "  SAME as bat: $($f.Name)" } else { "  DIFFERENT: $($f.Name)`n  $b`n  $c" }
}
