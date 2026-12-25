@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build-installer.ps1"
if errorlevel 1 pause
