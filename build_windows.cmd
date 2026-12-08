@echo off
setlocal enabledelayedexpansion
set "ROOT=%~dp0"
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
if not defined STEINBERG_ASIO_SDK set "STEINBERG_ASIO_SDK=C:\SDKs\ASIOSDK2.3\ASIOSDK"
set "ASIO_ARGS="
if exist "%STEINBERG_ASIO_SDK%\common\asio.h" set "ASIO_ARGS=-DNETAUDIOVS_BUILD_WINDOWS_ASIO=ON -DSTEINBERG_ASIO_SDK=%STEINBERG_ASIO_SDK%"
set "CMAKE="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%I"
  if defined VSROOT (
    set "CANDIDATE=!VSROOT!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if exist "!CANDIDATE!" set "CMAKE=!CANDIDATE!"
  )
)
if not defined CMAKE for /f "delims=" %%I in ('where cmake 2^>nul') do if not defined CMAKE set "CMAKE=%%I"
if not defined CMAKE (
  echo CMake missing. Install Visual Studio C++ workload with CMake.
  exit /b 1
)
for %%I in ("%CMAKE%") do set "PATH=%%~dpI;%PATH%"
set "BUILD_DIR=%ROOT%build-win-msvc"
echo CMake: %CMAKE%
echo ASIO SDK: %STEINBERG_ASIO_SDK%
cmake -S "%ROOT%." -B "%BUILD_DIR%" -DNETAUDIOVS_BUILD_TESTS=ON -DNETAUDIOVS_BUILD_WINDOWS_UI=ON %ASIO_ARGS%
if errorlevel 1 exit /b %errorlevel%
cmake --build "%BUILD_DIR%" --config Release
if errorlevel 1 exit /b %errorlevel%
ctest --test-dir "%BUILD_DIR%" -C Release --output-on-failure
if errorlevel 1 exit /b %errorlevel%
echo Build and tests passed.
echo   UI     : %BUILD_DIR%\Release\NetAudioVSControl.exe
echo   daemon : %BUILD_DIR%\Release\netaudiovs.exe
echo   ASIO   : %BUILD_DIR%\drivers\windows\Release\NetAudioVS_ASIO.dll
