@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
  echo Please run as Administrator.
  pause
  exit /b 1
)

set "DIR=%~dp0"
set "WDM_DIR=%DIR%wdm"
set "CERT=%WDM_DIR%\NetAudioVS_Test.cer"
set "INF=%WDM_DIR%\NetAudioVS_WaveRT.inf"
set "SETUP=%DIR%netaudiovs_wdm_setup.exe"

if not exist "!INF!" (
  echo Missing "!INF!"
  exit /b 1
)
if not exist "!SETUP!" (
  echo Missing "!SETUP!"
  exit /b 1
)

if exist "!CERT!" (
  echo Importing NetAudioVS Test Signing certificate...
  certutil -addstore -f Root "!CERT!" >nul
  certutil -addstore -f TrustedPublisher "!CERT!" >nul
)

echo Checking Test Signing Mode...
set "TS_ON=0"
for /f "tokens=1,2" %%A in ('bcdedit /enum {current} 2^>nul ^| findstr /i "testsigning"') do (
  if /i "%%B"=="Yes" set "TS_ON=1"
)

if "!TS_ON!"=="0" (
  echo Enabling Test Signing Mode...
  bcdedit /set testsigning on
  if errorlevel 1 (
    echo Failed to enable Test Signing Mode ^(Secure Boot may be enabled in BIOS/UEFI^).
    exit /b 1
  )
  reg add "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce" /v NetAudioVS_FinishWDM /t REG_SZ /d "\"!DIR!install_wdm.cmd\"" /f >nul
  echo Test Signing enabled. Please reboot; WDM driver setup will resume automatically on login.
  exit /b 3010
)

echo Installing WDM WaveRT device ^(ROOT\NetAudioVS_WaveRT^)...
"!SETUP!" install "!INF!" ROOT\NetAudioVS_WaveRT
set "RC=!errorlevel!"
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce" /v NetAudioVS_FinishWDM /f >nul 2>&1
if not "!RC!"=="0" if not "!RC!"=="3010" (
  echo WDM installation failed with code !RC!.
  exit /b !RC!
)
echo WDM WaveRT driver installed successfully!
exit /b 0
