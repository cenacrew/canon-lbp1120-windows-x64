@echo off
setlocal
chcp 65001 >nul
title Installation Canon LBP-1120
net session >nul 2>&1
if errorlevel 1 (
  echo Demande des droits administrateur...
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
set "SRC=%~dp0"
set "DST=%ProgramFiles%\LBP1120"
set "DATA=%ProgramData%\LBP1120"
set "NOM=Canon LBP-1120"
if not exist "%SRC%lbp1120.exe" goto manque
if not exist "%SRC%gs\bin\gswin64c.exe" goto manque

echo [1/5] Copie des fichiers...
sc query LBP1120 >nul 2>&1 && powershell -NoProfile -Command "Stop-Service LBP1120 -Force -ErrorAction SilentlyContinue"
robocopy "%SRC%." "%DST%" /E /XD "%SRC%vcredist" /NFL /NDL /NJH /NJS /NP >nul
if errorlevel 8 goto erreur
rem Ghostscript a besoin du runtime Visual C++ : installeur officiel Microsoft, seulement s'il manque
if not exist "%SystemRoot%\System32\vcruntime140_1.dll" "%SRC%vcredist\vcredist_x64.exe" /install /quiet /norestart
if not exist "%SystemRoot%\System32\vcruntime140_1.dll" goto erreur

echo [2/5] Dossier de travail...
if not exist "%DATA%\spool" mkdir "%DATA%\spool"
rem Documents en attente : lisibles seulement par le système, les administrateurs et LocalService (Ghostscript)
icacls "%DATA%\spool" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F *S-1-5-19:(OI)(CI)M >nul
if errorlevel 1 goto erreur

echo [3/5] Service...
sc query LBP1120 >nul 2>&1
if errorlevel 1 (
  sc create LBP1120 binPath= "\"%DST%\lbp1120.exe\" service" start= auto DisplayName= "Impression Canon LBP-1120" >nul
  if errorlevel 1 goto erreur
)
sc failure LBP1120 reset= 86400 actions= restart/5000/restart/5000/restart/60000 >nul
sc start LBP1120 >nul
powershell -NoProfile -Command "for($i=0;$i -lt 20;$i++){try{$c=New-Object Net.Sockets.TcpClient('127.0.0.1',9100);$c.Close();exit 0}catch{Start-Sleep -Milliseconds 500}};exit 1"
if errorlevel 1 goto erreur

echo [4/5] Imprimante Windows...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; try { $n='%NOM%'; $d='Microsoft PS Class Driver'; if(-not(Get-PrinterDriver -Name $d -ErrorAction SilentlyContinue)){Add-PrinterDriver -Name $d}; if(-not(Get-PrinterPort -Name 'LBP1120' -ErrorAction SilentlyContinue)){Add-PrinterPort -Name 'LBP1120' -PrinterHostAddress '127.0.0.1' -PortNumber 9100}; if(-not(Get-Printer -Name $n -ErrorAction SilentlyContinue)){Add-Printer -Name $n -DriverName $d -PortName 'LBP1120'}; try{Set-PrintConfiguration -PrinterName $n -PaperSize A4 -Color $false}catch{Write-Host 'Note : format A4 a choisir a la main.'}; exit 0 } catch { Write-Host $_; exit 1 }"
if errorlevel 1 goto erreur

echo [5/5] Etat de l'imprimante :
"%DST%\lbp1120.exe" etat
echo.
echo Installation terminée. L'imprimante s'appelle "%NOM%".
choice /C ON /M "Imprimer une page de test Windows maintenant (O/N)"
if not errorlevel 2 rundll32 printui.dll,PrintUIEntry /k /n "%NOM%"
echo.
echo En cas de souci, le journal est ici : %DATA%\journal.txt
pause
exit /b 0

:manque
echo ERREUR : fichiers manquants. Copiez le dossier complet de la clé USB.
pause
exit /b 1
:erreur
echo.
echo ERREUR : l'installation a échoué à l'étape ci-dessus.
echo Journal : %DATA%\journal.txt
pause
exit /b 1
