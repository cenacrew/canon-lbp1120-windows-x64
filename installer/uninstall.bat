@echo off
setlocal
chcp 65001 >nul
title Désinstallation Canon LBP-1120
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
cd /d "%SystemRoot%"
echo Suppression de l'imprimante, du port et du service...
powershell -NoProfile -Command "Remove-Printer -Name 'Canon LBP-1120' -ErrorAction SilentlyContinue; Start-Sleep 2; Remove-PrinterPort -Name 'LBP1120' -ErrorAction SilentlyContinue; Stop-Service LBP1120 -Force -ErrorAction SilentlyContinue; exit 0"
sc delete LBP1120 >nul 2>&1
timeout /t 2 /nobreak >nul
echo Suppression des fichiers...
if exist "%ProgramData%\LBP1120" rmdir /s /q "%ProgramData%\LBP1120"
echo Terminé.
pause
if exist "%ProgramFiles%\LBP1120" (goto) 2>nul & rmdir /s /q "%ProgramFiles%\LBP1120"
