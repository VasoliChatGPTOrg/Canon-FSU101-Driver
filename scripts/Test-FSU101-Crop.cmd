@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Test-FSU101-Geometry.ps1" -Standalone -Crop %*
if errorlevel 1 echo Crop test failed. Check the message above.
pause
