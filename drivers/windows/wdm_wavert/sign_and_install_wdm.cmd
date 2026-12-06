@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
  echo Run this script from an Administrator Command Prompt / PowerShell.
  exit /b 1
)

set "HERE=%~dp0"
set "PKG=%HERE%out\x64\Release\OpenDVS_WaveRT"
if not exist "!PKG!\OpenDVS_WaveRT.sys" (
  echo OpenDVS_WaveRT.sys not found in "!PKG!". Run build_wdm.cmd first.
  exit /b 1
)

set "SIGNTOOL=C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"
set "DEVCON=C:\Program Files (x86)\Windows Kits\10\Tools\10.0.26100.0\x64\devcon.exe"
if not exist "!SIGNTOOL!" (
  echo signtool.exe not found at "!SIGNTOOL!"
  exit /b 1
)

echo Creating/reusing local OpenDVS Test Signing certificate...
powershell -NoProfile -Command "$c = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq 'CN=OpenDVS Test Signing' } | Select-Object -First 1; if (-not $c) { $c = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=OpenDVS Test Signing' -CertStoreLocation 'Cert:\LocalMachine\My' }; $tmp = Join-Path $env:TEMP 'OpenDVS_Test.cer'; Export-Certificate -Cert $c -FilePath $tmp -Force | Out-Null; Import-Certificate -FilePath $tmp -CertStoreLocation 'Cert:\LocalMachine\Root' | Out-Null; Import-Certificate -FilePath $tmp -CertStoreLocation 'Cert:\LocalMachine\TrustedPublisher' | Out-Null; Remove-Item $tmp -Force; Write-Output $c.Thumbprint" > "%TEMP%\opendvs_thumb.txt"
if errorlevel 1 exit /b 1
set /p THUMB=<"%TEMP%\opendvs_thumb.txt"
del "%TEMP%\opendvs_thumb.txt" >nul 2>&1
if "!THUMB!"=="" (
  echo Failed to obtain test certificate thumbprint.
  exit /b 1
)

"!SIGNTOOL!" sign /v /sm /fd SHA256 /s My /sha1 "!THUMB!" "!PKG!\OpenDVS_WaveRT.sys"
if errorlevel 1 exit /b 1
for %%F in ("!PKG!\*.cat") do (
  "!SIGNTOOL!" sign /v /sm /fd SHA256 /s My /sha1 "!THUMB!" "%%~fF"
  if errorlevel 1 exit /b 1
)

if exist "!DEVCON!" (
  echo Installing virtual audio device node ROOT\OpenDVS_WaveRT...
  "!DEVCON!" remove ROOT\OpenDVS_WaveRT >nul 2>&1
  "!DEVCON!" install "!PKG!\OpenDVS_WaveRT.inf" ROOT\OpenDVS_WaveRT
  if errorlevel 1 exit /b 1
) else (
  echo devcon.exe not found; staging driver package with pnputil...
  pnputil /add-driver "!PKG!\OpenDVS_WaveRT.inf" /install
  if errorlevel 1 exit /b 1
)

echo.
echo Done. If Test Signing Mode is not enabled yet, run as Administrator and reboot:
echo   bcdedit /set testsigning on
