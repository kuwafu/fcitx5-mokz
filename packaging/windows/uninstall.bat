@echo off
setlocal
set "MOKZ_SCRIPT=%~dp0bin\uninstall.ps1"
if not exist "%MOKZ_SCRIPT%" (
    echo [ERROR] "%MOKZ_SCRIPT%" was not found.
    echo Please extract the entire ZIP archive before running uninstall.bat.
    pause
    exit /b 1
)
net session >nul 2>&1
if %errorlevel% neq 0 (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$s = $env:MOKZ_SCRIPT; Start-Process -FilePath 'powershell.exe' -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File \"' + $s + '\" -PauseOnExit') -Verb RunAs"
    exit /b %errorlevel%
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%MOKZ_SCRIPT%" -PauseOnExit
exit /b %errorlevel%
