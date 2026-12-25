@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\enable-uiaccess.ps1"
if errorlevel 1 pause
