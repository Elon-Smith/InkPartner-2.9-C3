@echo off
cd /d "%~dp0"
python -c "import tkinter, serial" >nul 2>&1
if errorlevel 1 (
  echo Python 3 with tkinter and pyserial is required.
  echo Install pyserial with: python -m pip install pyserial
  pause
  exit /b 1
)
where pythonw.exe >nul 2>&1
if errorlevel 1 (
  echo pythonw.exe was not found. Check your Python installation and PATH.
  pause
  exit /b 1
)
start "" pythonw.exe "%~dp0tools\quick_flash.py"
