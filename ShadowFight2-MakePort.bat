@echo off
rem Double-click me. Everything else is automatic.
chcp 65001 >nul
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0ShadowFight2-MakePort.ps1"
pause
