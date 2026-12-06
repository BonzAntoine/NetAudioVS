@echo off
REM Registers the OpenDVS ASIO driver for the current user + machine (run as Administrator).
setlocal
set "DLL=%~dp0..\..\..\build-win-msvc\drivers\windows\Release\OpenDVS_ASIO.dll"
if not exist "%DLL%" (
  echo Driver not found: %DLL%
  echo Run build_windows.cmd first.
  exit /b 1
)
regsvr32 "%DLL%"
endlocal
