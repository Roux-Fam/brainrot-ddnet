@echo off
setlocal
cd /d "%~dp0"
set "VCToolsVersion=14.44.35207"

cmake -S . -B build-msvc -G "Visual Studio 17 2022" -A x64 ^
  -DCLIENT=OFF ^
  -DTOOLS=OFF ^
  -DVIDEORECORDER=OFF ^
  -DVULKAN=OFF ^
  -DAUTOUPDATE=OFF ^
  -DDOWNLOAD_GTEST=OFF ^
  -DPREFER_BUNDLED_LIBS=ON
if errorlevel 1 exit /b %errorlevel%

powershell.exe -NoProfile -Command "$serverPath = [IO.Path]::GetFullPath('%~dp0build-msvc\Release\DDNet-Server.exe'); Get-Process 'DDNet-Server' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $serverPath } | Stop-Process -Force"
cmake --build build-msvc --config Release --target game-server stealtee_data_sync --parallel
exit /b %errorlevel%
