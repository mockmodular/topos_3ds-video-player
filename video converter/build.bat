@echo off
rem Builds "topos converter.exe" with the C# compiler that is part of Windows. Nothing to install.
cd /d "%~dp0"
set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist dist mkdir dist
"%CSC%" /nologo /target:winexe /platform:anycpu /optimize+ /warn:4 /codepage:65001 /win32icon:src\app.ico /win32manifest:src\app.manifest /r:System.Windows.Forms.dll /r:System.Drawing.dll "/out:dist\topos converter.exe" src\Core.cs src\Subtitles.cs src\Controls.cs src\App.cs
exit /b %errorlevel%
