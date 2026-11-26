@echo off
setlocal
title GridFormLab-Hybrid Web Studio
echo ============================================================
echo   GridFormLab-Hybrid Web Studio Launcher
echo ============================================================
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\start_web.ps1" %*
set "EXITCODE=%ERRORLEVEL%"
if not "%EXITCODE%"=="0" (
    echo.
    echo [ERROR] Launcher exited with code %EXITCODE%.
    if /I not "%~1"=="-CheckOnly" pause
)
exit /b %EXITCODE%
