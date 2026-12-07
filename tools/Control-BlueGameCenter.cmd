@echo off
setlocal EnableExtensions DisableDelayedExpansion
if not "%~4"=="" goto usage
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Control-BlueGameCenter.ps1" -GameCenterPath "%~1" -Action "%~2" -ResultFile "%~3"
exit /b %ERRORLEVEL%
:usage
echo {"success":false,"exitCode":2,"message":"Expected EXE path, action 1 or 0, and optional result.json path."}
exit /b 2
