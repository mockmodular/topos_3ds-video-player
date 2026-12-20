# Runs UiTest. Run odd.ps1 first, it makes the sources. Pictures end up in <Work>\shots.
param([string]$Work = "$env:TEMP\topos_ui_test", [string]$Src = "$env:TEMP\topos_odd_test", [double]$Scale = 0)   # -Scale 1.5 imitates 150 % display scaling
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$root = Split-Path $PSScriptRoot
$app = "$root\src\App.cs"
New-Item -ItemType Directory $Work -Force | Out-Null
if ($Scale) {
  $t = [IO.File]::ReadAllText($app).Replace('dpi = g.DpiX / 96f', "dpi = ${Scale}f").Replace('Font = SystemFonts.MessageBoxFont;', "Font = new Font(SystemFonts.MessageBoxFont.FontFamily, SystemFonts.MessageBoxFont.SizeInPoints * ${Scale}f);")
  $app = "$Work\AppScaled.cs"; [IO.File]::WriteAllText($app, $t)
}
& "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe" /nologo /codepage:65001 /main:UiTest /win32manifest:"$root\src\app.manifest" /r:System.Windows.Forms.dll /r:System.Drawing.dll /out:"$Work\UiTest.exe" "$root\src\Core.cs" "$root\src\Subtitles.cs" "$root\src\Controls.cs" $app "$PSScriptRoot\UiTest.cs"
if ($LASTEXITCODE) { exit 1 }
& "$Work\UiTest.exe" $Src $Work "$root\dist\ffmpeg.exe"
Start-Sleep 1
"  after the converter was killed: $(@(Get-Process ffmpeg -ErrorAction SilentlyContinue).Count)"
