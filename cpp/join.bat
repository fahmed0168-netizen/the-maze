@echo off
cd /d "%~dp0"
set ADDR=
set /p ADDR=Address your friend sent you (wss://xxxx.trycloudflare.com), or a WiFi IP:
if "%ADDR%"=="" set ADDR=127.0.0.1

rem a full URL is used exactly as given, wss:// or ws://
echo %ADDR% | findstr /i "://" >nul
if not errorlevel 1 goto useAsIs

rem a Cloudflare tunnel name is TLS on port 443 and never the WiFi port
echo %ADDR% | findstr /i "trycloudflare.com" >nul
if not errorlevel 1 (
  start "" MAZEBOUND.exe --net-connect wss://%ADDR% --room MAZE
  goto end
)

rem a WiFi address that already carries its port, like 192.168.1.23:47101
echo %ADDR% | findstr ":" >nul
if not errorlevel 1 goto useAsIs

rem a bare WiFi address, which needs the game's port
start "" MAZEBOUND.exe --net-connect %ADDR%:47101 --room MAZE
goto end

:useAsIs
start "" MAZEBOUND.exe --net-connect %ADDR% --room MAZE

:end
