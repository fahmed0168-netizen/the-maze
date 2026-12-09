@echo off
cd /d "%~dp0"
set ADDR=
set /p ADDR=Address your friend sent you (for example xxxx.trycloudflare.com), or a WiFi IP:
if "%ADDR%"=="" set ADDR=127.0.0.1
echo %ADDR% | findstr /i "://" >nul
if errorlevel 1 (
  echo %ADDR% | findstr ":" >nul
  if errorlevel 1 (
    start "" MAZEBOUND.exe --net-connect %ADDR%:47101 --room MAZE
  ) else (
    start "" MAZEBOUND.exe --net-connect %ADDR% --room MAZE
  )
) else (
  start "" MAZEBOUND.exe --net-connect %ADDR% --room MAZE
)
