@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Test-FSU101-AutoButtons.ps1" %*
if errorlevel 1 echo Automatic button test failed. Check the message above.
pause
