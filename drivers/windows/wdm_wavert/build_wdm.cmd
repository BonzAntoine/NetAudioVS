@echo off
setlocal enabledelayedexpansion
set "HERE=%~dp0"
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"

set "MSBUILD="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%I"
  if defined VSROOT (
    set "CANDIDATE=!VSROOT!\MSBuild\Current\Bin\amd64\MSBuild.exe"
    if exist "!CANDIDATE!" set "MSBUILD=!CANDIDATE!"
  )
)
if not defined MSBUILD (
  echo MSBuild not found. Install Visual Studio C++ workload + WDK 10.
  exit /b 1
)

echo MSBuild: %MSBUILD%
"%MSBUILD%" "%HERE%NetAudioVS_WaveRT.vcxproj" ^
  /t:Build ^
  /p:Configuration=%CONFIG% ^
  /p:Platform=x64 ^
  /p:VisualStudioVersion=17.0 ^
  /m
if errorlevel 1 exit /b %errorlevel%

echo.
echo Built WDM package in:
echo   %HERE%out\x64\%CONFIG%\NetAudioVS_WaveRT\
dir /b "%HERE%out\x64\%CONFIG%\NetAudioVS_WaveRT\" 2>nul
