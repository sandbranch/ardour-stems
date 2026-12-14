@echo off
rem Runs install.ps1 without changing the system's PowerShell script policy.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
pause
