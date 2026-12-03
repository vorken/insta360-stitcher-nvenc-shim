@echo off
setlocal
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Launch-Setup.ps1" -Action Install
set "setupResult=%ERRORLEVEL%"
echo.
if "%setupResult%"=="0" goto finished
echo Installation did not complete. See the message above or the setup dialog.
pause
:finished
exit /b %setupResult%
