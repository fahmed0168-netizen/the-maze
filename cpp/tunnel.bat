@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"
set PORT=47101
set ROOM=MAZE

if not exist cloudflared.exe goto nocloudflared
if exist selftest.txt del selftest.txt
if exist hostlog.txt del hostlog.txt

echo MAZEBOUND - play over the internet
echo.
echo  1. starting the game as host on this PC (it drops straight into the maze).
echo     THAT game window is the one to keep open - this window is just the tunnel.
start "" MAZEBOUND.exe --net-host %PORT% --room %ROOM%

echo     waiting for the host to listen on port %PORT%...
set LISTEN=no
for /l %%i in (1,1,20) do (
  if "!LISTEN!"=="no" (
    netstat -ano | findstr /i "LISTENING" | findstr ":%PORT%" >nul 2>&1
    if errorlevel 1 (
      timeout /t 1 /nobreak >nul
    ) else (
      set LISTEN=yes
    )
  )
)
if "!LISTEN!"=="yes" (
  echo     host is listening on port %PORT%
) else (
  echo     WARNING: nothing is listening on port %PORT%.
  echo     The game window may not have opened. The check below will say so.
)

set ATTEMPT=0
:attempt
set /a ATTEMPT+=1
if %ATTEMPT% GTR 4 goto notunnel
echo.
echo  2. opening the Cloudflare tunnel (attempt %ATTEMPT% of 4)...
if exist cf.log del cf.log
start "" /b cmd /c "cloudflared.exe tunnel --url http://127.0.0.1:%PORT% --no-autoupdate > cf.log 2>&1"

set URL=
for /f "usebackq delims=" %%u in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tunnel-url.ps1"`) do set URL=%%u

if not defined URL (
  findstr /c:"429" cf.log >nul 2>&1
  if not errorlevel 1 (
    echo    Cloudflare is busy with this address right now ^(429^).
    echo    Waiting 30 seconds and trying again...
    timeout /t 30 /nobreak >nul
    goto attempt
  )
  echo    No address came back from Cloudflare.
  goto notunnel
)

set WSS=!URL:https://=wss://!
echo.
echo  3. YOUR ADDRESS IS:   !WSS!
echo.
echo     Send that whole line to your friend. They run join.bat and paste it as it is.
echo.
echo  4. checking that the address resolves at all, through 1.1.1.1...
set RNAME=!WSS:wss://=!
nslookup !RNAME! 1.1.1.1 > dns.txt 2>&1
findstr /i /c:"Name:" dns.txt >nul 2>&1
if errorlevel 1 (
  echo     no name came back from 1.1.1.1 yet. A new tunnel name can take a few seconds;
  echo     the check below keeps trying for 30 seconds before it gives up.
) else (
  echo     the address resolves.
)
echo --- dns through 1.1.1.1 --->> selftest.txt
type dns.txt >> selftest.txt 2>nul
echo.
echo  5. checking that the tunnel really reaches this PC...
echo     (the lines below come from a hidden copy of the game: it has no window of its own)
echo.
set MAZE_NO_AUDIO=1
MAZEBOUND.exe --net-selftest !WSS! --net-check-port %PORT% --room %ROOM%
set MAZE_NO_AUDIO=

findstr /c:"SELFTEST OK" selftest.txt >nul 2>&1
if errorlevel 1 goto selftestfailed

echo.
echo  TUNNEL OK - a second copy of the game reached this host through Cloudflare.
echo  TUNNEL OK url=!WSS!>> selftest.txt
goto playing

:selftestfailed
echo.
findstr /c:"SELFTEST VERDICT" selftest.txt
findstr /c:"ADDRESS did not resolve" selftest.txt >nul 2>&1
if not errorlevel 1 (
  echo  TUNNEL FAILED - the ADDRESS did not resolve.
  echo  TUNNEL FAILED - the address did not resolve>> selftest.txt
  echo.
  echo  This is a name lookup problem, not the game and not the tunnel. Run tunnel.bat
  echo  again: the address is different every time, and the next one may resolve at once.
  goto failedtail
)
findstr /c:"TUNNEL refused" selftest.txt >nul 2>&1
if not errorlevel 1 (
  echo  TUNNEL FAILED - the TUNNEL refused the connection ^(the edge said no^).
  echo  TUNNEL FAILED - the tunnel refused the connection>> selftest.txt
  goto failedtail
)
findstr /c:"GAME did not answer" selftest.txt >nul 2>&1
if not errorlevel 1 (
  echo  TUNNEL FAILED - the tunnel was OPEN but the GAME did not answer.
  echo  TUNNEL FAILED - the tunnel was open but the game did not answer>> selftest.txt
  goto failedtail
)
echo  TUNNEL FAILED - no reason was recorded.
echo  TUNNEL FAILED - no reason recorded>> selftest.txt
:failedtail
echo.
echo  What the game's own server logged - every accept, the bytes of every handshake read, and
echo  the reason every connection closed:
echo.
type hostlog.txt 2>nul
echo.
echo  How the host's own loop was keeping up ^(a stall shows here^):
findstr /c:"poll gap" hostlog.txt 2>nul
if errorlevel 1 echo    no stalls over 250ms.
echo.
echo  What cloudflared itself said about reaching this game (its own log):
echo --- host log --->> selftest.txt
type hostlog.txt >> selftest.txt 2>nul
echo --- cloudflared log --->> selftest.txt
findstr /i /c:"ERR" /c:"error" /c:"Unable to reach" /c:"dial" /c:"refused" /c:"502" cf.log >> selftest.txt
findstr /i /c:"ERR" /c:"error" /c:"Unable to reach" /c:"dial" /c:"refused" cf.log
echo.
echo  What the edge answered, and what was sent, is in these lines:
echo.
type selftest.txt
echo.
echo  Send selftest.txt (or a photo of the lines above) and the address line.
goto playing

:notunnel
echo.
echo  TUNNEL FAILED - Cloudflare did not give this PC an address.
echo  TUNNEL FAILED - cloudflared could not start a tunnel>> selftest.txt
echo  The game is still running as a host. For two PCs on the same WiFi,
echo  run host.bat and join.bat instead, and use this PC's WiFi address.
goto playing

:nocloudflared
echo  cloudflared.exe is missing from this folder, so there is no tunnel.
echo  For two PCs on the same WiFi, use host.bat and join.bat instead.
echo  TUNNEL FAILED - cloudflared.exe not found> selftest.txt
pause
exit /b 1

:playing
echo.
echo  Leave this window open while you play: closing it ends the tunnel.
echo  selftest.txt next to this file has the result of the check above.
echo.
pause
