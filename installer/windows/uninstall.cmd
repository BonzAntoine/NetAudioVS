@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set "DIR=%~dp0"
echo Uninstalling NetAudioVS...

taskkill /F /IM NetAudioVSControl.exe >nul 2>&1
taskkill /F /IM netaudiovs.exe >nul 2>&1

if exist "!DIR!netaudiovs_wdm_setup.exe" (
  echo Removing WDM WaveRT device...
  "!DIR!netaudiovs_wdm_setup.exe" uninstall ROOT\NetAudioVS_WaveRT
)

for /f "tokens=*" %%I in ('pnputil /enum-drivers 2^>nul') do (
  set "LINE=%%I"
  if /i "!LINE:Published Name:=!" neq "!LINE!" (
    for /f "tokens=3" %%N in ("!LINE!") do set "CUR_OEM=%%N"
  )
  if /i "!LINE:NetAudioVS_WaveRT.inf=!" neq "!LINE!" (
    if defined CUR_OEM (
      echo Deleting driver package !CUR_OEM!...
      pnputil /delete-driver !CUR_OEM! /uninstall /force >nul 2>&1
    )
  )
)

if exist "!DIR!NetAudioVS_ASIO.dll" (
  echo Unregistering ASIO driver...
  regsvr32 /u /s "!DIR!NetAudioVS_ASIO.dll"
)

echo Removing firewall rules, shortcuts, and registry entries...
netsh advfirewall firewall delete rule name="NetAudioVS AES67 Daemon" >nul 2>&1
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce" /v NetAudioVS_FinishWDM /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\NetAudioVS" /f >nul 2>&1
del /F /Q "%PUBLIC%\Desktop\NetAudioVS Control.lnk" >nul 2>&1
rmdir /S /Q "%ProgramData%\Microsoft\Windows\Start Menu\Programs\NetAudioVS" >nul 2>&1

echo Removing installation directory...
set "TMP_BAT=%TEMP%\netaudiovs_cleanup_%RANDOM%.cmd"
(
  echo @echo off
  echo ping -n 2 127.0.0.1 ^>nul
  echo rmdir /S /Q "!DIR!"
  echo del /F /Q "%%~f0"
) > "!TMP_BAT!"
start "" /min cmd /c "!TMP_BAT!"
echo NetAudioVS uninstalled.
exit /b 0
