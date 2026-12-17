@echo off
"%~dp0fsu101-scan.exe" --test-scan
set "scan_result=%errorlevel%"
echo.
echo The scan log is in "%LOCALAPPDATA%\FSU101-last-scan.log".
pause
exit /b %scan_result%
