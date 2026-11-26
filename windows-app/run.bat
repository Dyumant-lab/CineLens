@echo off
rem Starts CineLens, rebuilding it first so you always run the latest code.
rem Messages appear as pop-ups because the Desktop shortcut runs this window minimised.
tasklist /FI "IMAGENAME eq CineLens.exe" 2>nul | find /I "CineLens.exe" >nul
if not errorlevel 1 (
    powershell -NoProfile -Command "Add-Type -AssemblyName PresentationFramework; [void][System.Windows.MessageBox]::Show('CineLens is already open. Close it first, then start it again to get the latest version.', 'CineLens')"
    exit /b 1
)
if not exist "%~dp0build" mkdir "%~dp0build"
set CINELENS_NO_PAUSE=1
call "%~dp0build.bat" >"%~dp0build\last-build.log" 2>&1
if errorlevel 1 (
    powershell -NoProfile -Command "Add-Type -AssemblyName PresentationFramework; [void][System.Windows.MessageBox]::Show('Updating CineLens failed. Details are in windows-app\build\last-build.log', 'CineLens')"
    exit /b 1
)
start "" "%~dp0build\CineLens.exe" %*
