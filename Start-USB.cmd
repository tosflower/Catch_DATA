@echo off
setlocal
cd /d "%~dp0"
chcp 65001 >nul
set "PYTHONUTF8=1"
set "PYTHONDONTWRITEBYTECODE=1"
set "PYTHONPATH=%CD%\.test-tools\web-runtime"
set "PY=python"
if exist "%USERPROFILE%\miniconda3\python.exe" set "PY=%USERPROFILE%\miniconda3\python.exe"
"%PY%" -c "import aiohttp, serial.tools.list_ports" >nul 2>&1
if errorlevel 1 (
  echo Installing local USB and web dependencies...
  "%PY%" -m pip install --target "%PYTHONPATH%" aiohttp pyserial
  if errorlevel 1 goto failed
)
if /i "%~1"=="--check" (
  "%PY%" phone\server.py --usb --check
  exit /b
)
"%PY%" phone\server.py --host 127.0.0.1 --port 8765 --open --usb %1
if not errorlevel 1 exit /b 0
:failed
echo Check Python, USB3 and COM port availability.
pause
exit /b 1
