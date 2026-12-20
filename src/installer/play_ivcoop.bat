@echo off
python "%~dp0ivcoop_launcher.py" %*
if errorlevel 1 (
    pause
    exit /b 1
)
