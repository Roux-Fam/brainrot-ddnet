@echo off
cd /d "%~dp0"
set "PATH=%~dp0build-msvc;%PATH%"
taskkill /IM DDNet-Server.exe /F >nul 2>&1
echo Starting DDNet server from %CD%
echo.
echo Build server:  build_server_msvc.bat
echo Do NOT run plain ninja from PowerShell - it rebuilds the client, not the server.
echo.
"%~dp0build-msvc\Release\DDNet-Server.exe" -f "%~dp0myServerconfig.cfg"
if errorlevel 1 (
	echo.
	echo Server exited with error %errorlevel%.
	echo If it crashes right after map load, run build_server_msvc.bat and try again.
	pause
)
