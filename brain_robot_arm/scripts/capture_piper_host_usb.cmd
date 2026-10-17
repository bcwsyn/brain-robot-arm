@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Run from an Administrator Windows terminal. No device/configuration changes.
rem Only creates an owned, bounded ETW session and converts its saved log.
set "PIPER_TRACE=PiperUSB_Queue_%RANDOM%_%RANDOM%"
set "PIPER_DIR=%~dp0..\..\log\%PIPER_TRACE%"
if exist "%PIPER_DIR%" (
  echo ERROR: Output directory already exists. Nothing was overwritten.
  exit /b 2
)
mkdir "%PIPER_DIR%"
if errorlevel 1 exit /b 2
set "PIPER_CREATED=0"
logman create trace -n "%PIPER_TRACE%" -o "%PIPER_DIR%\usb.etl" -f bincirc -max 64 -rf 00:03:00
if errorlevel 1 goto failed
set "PIPER_CREATED=1"
logman update trace -n "%PIPER_TRACE%" -p Microsoft-Windows-USB-USBXHCI "(Default,HeadersBusTrace)"
if errorlevel 1 goto failed
logman update trace -n "%PIPER_TRACE%" -p Microsoft-Windows-USB-UCX "(Default,HeadersBusTrace)"
if errorlevel 1 goto failed
logman update trace -n "%PIPER_TRACE%" -p Microsoft-Windows-USB-USBHUB3 "(Default,HeadersBusTrace)"
if errorlevel 1 goto failed
logman start -n "%PIPER_TRACE%"
if errorlevel 1 goto failed
echo.
echo READY - reply in chat immediately: capture started
echo Session: %PIPER_TRACE%
echo Keep this terminal open. Capture stops after 180 seconds.
echo Output: %PIPER_DIR%
timeout /t 180 /nobreak >nul
rem A stop error may simply mean the independent 180-second limit elapsed.
logman stop -n "%PIPER_TRACE%"
logman delete -n "%PIPER_TRACE%"
set "PIPER_CREATED=0"
if not exist "%PIPER_DIR%\*.etl" (
  echo ERROR: No ETL found. Do not restart automatically; send this output.
  exit /b 3
)
set "PIPER_ETL_COUNT=0"
for %%F in ("%PIPER_DIR%\*.etl") do (
  set "PIPER_ETL=%%~fF"
  set /a PIPER_ETL_COUNT+=1 >nul
)
if not "%PIPER_ETL_COUNT%"=="1" (
  echo ERROR: Expected one ETL. Files preserved; send this output.
  exit /b 3
)
tracerpt "%PIPER_ETL%" -o "%PIPER_DIR%\usb.xml" -of XML -export "%PIPER_DIR%\usb_schema.man" -summary "%PIPER_DIR%\usb_summary.txt"
if errorlevel 1 (
  echo ERROR: Conversion failed. ETL preserved; do not recapture.
  exit /b 4
)
echo DONE - files are already in the shared, Git-ignored log directory.
echo Output: %PIPER_DIR%
exit /b 0

:failed
echo ERROR: Trace setup failed. Do not retry automatically; send this output.
if "%PIPER_CREATED%"=="1" (
  logman stop -n "%PIPER_TRACE%"
  logman delete -n "%PIPER_TRACE%"
)
exit /b 1
