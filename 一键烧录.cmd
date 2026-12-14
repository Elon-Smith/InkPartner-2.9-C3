@echo off
cd /d "%~dp0"
where pythonw.exe >nul 2>&1
if errorlevel 1 (
  echo pythonw.exe was not found. Check your Python installation and PATH.
  pause
  exit /b 1
)
rem Missing tkinter or pyserial is reported in the window; no extra Python start here.
start "" pythonw.exe "%~dp0tools\quick_flash.py"
