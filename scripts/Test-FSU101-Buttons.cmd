@echo off
powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Test-FSU101-Buttons.ps1"
if errorlevel 1 echo Button comparison was incomplete. Check the message above.
pause
