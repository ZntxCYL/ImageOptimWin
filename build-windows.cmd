@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo Building native Windows x64 package (CMake + MSVC + Python 3)...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0native\build.ps1"
if errorlevel 1 (
  echo Build failed. Check CMake, Visual Studio C++ tools, Python 3 and network.
  pause
  exit /b 1
)
echo dist\ImageOptimWin-native-win-x64.zip
pause
