@echo off
REM Removes the OpenDVS ASIO driver registration.
setlocal
set "DLL=%~dp0..\..\..\build-win-msvc\drivers\windows\Release\OpenDVS_ASIO.dll"
if not exist "%DLL%" (
  echo Driver not found: %DLL%
  exit /b 1
)
regsvr32 /u "%DLL%"
endlocal
