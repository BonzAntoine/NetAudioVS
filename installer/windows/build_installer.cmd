@echo off
setlocal enabledelayedexpansion
set "HERE=%~dp0"
for %%I in ("%HERE%..\..") do set "ROOT=%%~fI"

echo === Step 1: Build user-space binaries, ASIO driver, and installer helpers ===
call "%ROOT%\build_windows.cmd"
if errorlevel 1 exit /b 1

set "WDM_PKG=%ROOT%\drivers\windows\wdm_wavert\out\x64\Release\NetAudioVS_WaveRT"
if not exist "!WDM_PKG!\NetAudioVS_WaveRT.sys" (
  echo === Step 2: Building WDM WaveRT driver ===
  call "%ROOT%\drivers\windows\wdm_wavert\build_wdm.cmd" Release
  if errorlevel 1 exit /b 1
)

echo === Step 3: Verify WDM signatures and export public certificate ===
set "DIST=%ROOT%\dist\NetAudioVS-Win64"
set "DIST_WDM=!DIST!\wdm"
if exist "!DIST!" rmdir /S /Q "!DIST!"
mkdir "!DIST!"
mkdir "!DIST_WDM!"

set "SIGNTOOL=C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"
powershell -NoProfile -Command ^
  "$sys = '!WDM_PKG!\NetAudioVS_WaveRT.sys'; $cat = '!WDM_PKG!\netaudiovs_wavert.cat'; " ^
  "$s1 = Get-AuthenticodeSignature $sys; $s2 = Get-AuthenticodeSignature $cat; " ^
  "if (-not $s1.SignerCertificate -or -not $s2.SignerCertificate) { exit 2 }; " ^
  "Export-Certificate -Cert $s1.SignerCertificate -FilePath '!DIST_WDM!\NetAudioVS_Test.cer' -Force | Out-Null"
if errorlevel 1 (
  echo WDM binaries are not signed yet. Creating/using CurrentUser NetAudioVS Test Signing certificate...
  powershell -NoProfile -Command ^
    "$c = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq 'CN=NetAudioVS Test Signing' } | Select-Object -First 1; " ^
    "if (-not $c) { $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=NetAudioVS Test Signing' -CertStoreLocation 'Cert:\CurrentUser\My' }; " ^
    "Export-Certificate -Cert $c -FilePath '!DIST_WDM!\NetAudioVS_Test.cer' -Force | Out-Null; " ^
    "Write-Output $c.Thumbprint" > "%TEMP%\netaudiovs_dist_thumb.txt"
  set /p DTHUMB=<"%TEMP%\netaudiovs_dist_thumb.txt"
  del "%TEMP%\netaudiovs_dist_thumb.txt" >nul 2>&1
  "!SIGNTOOL!" sign /v /fd SHA256 /s My /sha1 "!DTHUMB!" "!WDM_PKG!\NetAudioVS_WaveRT.sys"
  if errorlevel 1 exit /b 1
  "!SIGNTOOL!" sign /v /fd SHA256 /s My /sha1 "!DTHUMB!" "!WDM_PKG!\netaudiovs_wavert.cat"
  if errorlevel 1 exit /b 1
)

echo === Step 4: Stage portable distribution folder ===
copy /Y "%ROOT%\build-win-msvc\Release\netaudiovs.exe" "!DIST!\" >nul
copy /Y "%ROOT%\build-win-msvc\Release\NetAudioVSControl.exe" "!DIST!\" >nul
copy /Y "%ROOT%\build-win-msvc\Release\netaudiovs_wdm_setup.exe" "!DIST!\" >nul
copy /Y "%ROOT%\build-win-msvc\Release\netaudiovs_setup_ui.exe" "!DIST!\" >nul
copy /Y "%ROOT%\build-win-msvc\drivers\windows\Release\NetAudioVS_ASIO.dll" "!DIST!\" >nul
copy /Y "!HERE!install_wdm.cmd" "!DIST!\" >nul
copy /Y "!HERE!uninstall.cmd" "!DIST!\" >nul
copy /Y "!WDM_PKG!\NetAudioVS_WaveRT.sys" "!DIST_WDM!\" >nul
copy /Y "!WDM_PKG!\NetAudioVS_WaveRT.inf" "!DIST_WDM!\" >nul
copy /Y "!WDM_PKG!\netaudiovs_wavert.cat" "!DIST_WDM!\" >nul

set "VER=0.4.1"
for /f "tokens=2 delims=v" %%V in ('"%ROOT%\build-win-msvc\Release\netaudiovs.exe" --version') do set "VER=%%V"

echo === Step 5: Package standalone NetAudioVS-v!VER!-Win64-Setup.exe ===
set "OUT_EXE=%ROOT%\dist\NetAudioVS-v!VER!-Win64-Setup.exe"
if exist "%ROOT%\dist\NetAudioVS-Setup.exe" del /F /Q "%ROOT%\dist\NetAudioVS-Setup.exe"
if exist "!OUT_EXE!" del /F /Q "!OUT_EXE!"

set "SFX_STAGE=%ROOT%\build-win-msvc\sfx_stage"
if exist "!SFX_STAGE!" rmdir /S /Q "!SFX_STAGE!"
mkdir "!SFX_STAGE!"

pushd "!DIST!"
tar.exe -a -c -f "!SFX_STAGE!\payload.zip" *
if errorlevel 1 (
  popd
  exit /b 1
)
popd

copy /Y "!HERE!setup_sfx.rc" "!SFX_STAGE!\" >nul
copy /Y "!HERE!setup_sfx.cpp" "!SFX_STAGE!\" >nul
set "RC_ICON_OPT="
if exist "!HERE!NetAudioVS.ico" (
  copy /Y "!HERE!NetAudioVS.ico" "!SFX_STAGE!\" >nul
  set "RC_ICON_OPT=/d HAS_NETAUDIOVS_ICON=1"
)

set "VSDEVCMD="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "!VSWHERE!" (
  for /f "usebackq delims=" %%I in (`"!VSWHERE!" -latest -products * -property installationPath`) do set "VSROOT=%%I"
  if defined VSROOT set "VSDEVCMD=!VSROOT!\Common7\Tools\VsDevCmd.bat"
)
if not defined VSDEVCMD (
  echo VsDevCmd.bat not found.
  exit /b 1
)

call "!VSDEVCMD!" -arch=amd64 -host_arch=amd64 -no_logo
pushd "!SFX_STAGE!"
rc.exe /nologo !RC_ICON_OPT! /fo setup_sfx.res setup_sfx.rc
if errorlevel 1 ( popd & exit /b 1 )
cl.exe /nologo /O2 /MT /std:c++17 /W4 /WX /EHsc /Fe:"!OUT_EXE!" setup_sfx.cpp setup_sfx.res ^
  /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTUAC:"level='requireAdministrator' uiAccess='false'" user32.lib shell32.lib
if errorlevel 1 ( popd & exit /b 1 )
popd

echo.
echo Installer ready:
echo   Single-file EXE : !OUT_EXE!
echo   Portable folder : !DIST!
