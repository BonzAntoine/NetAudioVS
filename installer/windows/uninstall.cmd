@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set "DIR=%~dp0"
echo Uninstalling OpenDVS...

taskkill /F /IM OpenDVSControl.exe >nul 2>&1
taskkill /F /IM opendvs.exe >nul 2>&1

if exist "!DIR!opendvs_wdm_setup.exe" (
  echo Removing WDM WaveRT device...
  "!DIR!opendvs_wdm_setup.exe" uninstall ROOT\OpenDVS_WaveRT
)

for /f "tokens=*" %%I in ('pnputil /enum-drivers 2^>nul') do (
  set "LINE=%%I"
  if /i "!LINE:Published Name:=!" neq "!LINE!" (
    for /f "tokens=3" %%N in ("!LINE!") do set "CUR_OEM=%%N"
  )
  if /i "!LINE:OpenDVS_WaveRT.inf=!" neq "!LINE!" (
    if defined CUR_OEM (
      echo Deleting driver package !CUR_OEM!...
      pnputil /delete-driver !CUR_OEM! /uninstall /force >nul 2>&1
    )
  )
)

if exist "!DIR!OpenDVS_ASIO.dll" (
  echo Unregistering ASIO driver...
  regsvr32 /u /s "!DIR!OpenDVS_ASIO.dll"
)

echo Removing firewall rules, shortcuts, and registry entries...
netsh advfirewall firewall delete rule name="OpenDVS AES67 Daemon" >nul 2>&1
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce" /v OpenDVS_FinishWDM /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OpenDVS" /f >nul 2>&1
del /F /Q "%PUBLIC%\Desktop\OpenDVS Control.lnk" >nul 2>&1
rmdir /S /Q "%ProgramData%\Microsoft\Windows\Start Menu\Programs\OpenDVS" >nul 2>&1

echo Removing installation directory...
set "TMP_BAT=%TEMP%\opendvs_cleanup_%RANDOM%.cmd"
(
  echo @echo off
  echo ping -n 2 127.0.0.1 ^>nul
  echo rmdir /S /Q "!DIR!"
  echo del /F /Q "%%~f0"
) > "!TMP_BAT!"
start "" /min cmd /c "!TMP_BAT!"
echo OpenDVS uninstalled.
exit /b 0
