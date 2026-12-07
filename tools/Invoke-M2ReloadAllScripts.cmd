@echo off
setlocal EnableExtensions DisableDelayedExpansion
if "%~1"=="" goto usage
if not "%~4"=="" goto usage
set "PS_ARGS=-NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Invoke-M2ReloadAllScripts.ps1" -M2ServerPath "%~1""
if not "%~2"=="" set "PS_ARGS=%PS_ARGS% -TimeoutSeconds "%~2""
if not "%~3"=="" set "PS_ARGS=%PS_ARGS% -ResultFile "%~3""
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" %PS_ARGS%
exit /b %ERRORLEVEL%
:usage
echo {"success":false,"exitCode":2,"message":"Usage: Invoke-M2ReloadAllScripts.cmd M2Server.exe [TimeoutSeconds] [Result.json]"}
exit /b 2
