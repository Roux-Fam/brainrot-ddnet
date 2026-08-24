@echo off
cd /d "%~dp0"
set "PATH=%~dp0build-msvc;%PATH%"
build-msvc\Release\DDNet-Server.exe -f myServerconfig.cfg
