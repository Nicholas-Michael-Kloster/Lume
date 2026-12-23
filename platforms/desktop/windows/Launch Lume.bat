@echo off
setlocal
cd /d "%~dp0"

where pythonw >nul 2>nul
if %ERRORLEVEL% EQU 0 (
    if exist "%~dp0lume_gui.py" (
        start "" pythonw "%~dp0lume_gui.py" %*
        exit /b 0
    )
    if exist "%~dp0..\..\..\python\lume_gui.py" (
        start "" pythonw "%~dp0..\..\..\python\lume_gui.py" %*
        exit /b 0
    )
)

powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0LumeDesktop.ps1"
