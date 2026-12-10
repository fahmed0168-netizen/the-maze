# MAZEBOUND v3.19.49 - Windows build

Unzip anywhere and run MAZEBOUND.exe. Keep the `assets` folder next to the exe; the intro cutscene
lives in `assets/cutscene` (480 frames plus the audio), so do not move or trim that folder.
Needs OpenGL 3.3. No install, no internet.

## Two players on the same WiFi - and how to tell what went wrong

The host presses ONLINE, then HOST. The HOST screen prints the address to send, twice: the tunnel
address and the "SAME WIFI - NO TUNNEL NEEDED" address (for example ws://192.168.1.20:47101).
If both machines are on the same router, use the SAME WIFI address. The guest presses ONLINE, JOIN,
pastes that address and presses CONNECT.

The HOST screen now says which of these is true:

- "WAITING - NOBODY HAS REACHED THIS PORT YET" - nothing has arrived at this PC yet. Either the
  address is wrong, the two machines are on different networks, or Windows Firewall dropped the
  connection (see below).
- "A PLAYER IS CONNECTED" - a connection did reach this PC and was accepted.

The log file next to the exe (mazebound-log.txt) records the same thing in more detail:

    srv: listen port=47101 bound to 0.0.0.0 (every interface)
    host: socket is listening: yes
    srv: accept id=1 peer=192.168.1.31:55472 open=1      <- something reached this PC

If the "srv: accept" line never appears, nothing ever reached this machine: it is a network or
firewall problem, not a game problem.

### If the guest cannot reach the host: allow the port through Windows Firewall

Open Command Prompt as Administrator on the HOST PC (Start, type cmd, right-click Command Prompt,
Run as administrator) and run this one line:

    netsh advfirewall firewall add rule name="MAZEBOUND LAN" dir=in action=allow protocol=TCP localport=47101 profile=private

To check that the game is actually listening, run this in the same window while the HOST screen is
open:

    netstat -an | findstr 47101

You want a line like `TCP    0.0.0.0:47101    0.0.0.0:0    LISTENING`. If that line is there, the
game is listening and the problem is the firewall or the network. If it is not there, the game is
not listening and the port is wrong.

To remove the rule later:

    netsh advfirewall firewall delete rule name="MAZEBOUND LAN"

Also make sure Windows has the network set to Private (Settings, Network and Internet, WiFi, your
network, Network profile: Private). On a Public profile Windows blocks incoming connections by
default, and the rule above only covers the private profile.

## What is new in v3.19.49

- The JOIN side now says which of four things went wrong instead of one vague line:
  the address could not be read, the address could not be resolved, the machine was reached but the
  answer was not a game (wrong port or something else on it), or the connection was opened and then
  the other side never answered the game handshake.
- "The other side did not respond" now means one thing only: a TCP connection was opened and the
  game's own handshake was not answered. If nothing answers at all (the usual firewall symptom) the
  guest now reports that the port could not be reached, which is a different message.
- The HOST screen shows the status line above the address, and never shows 127.0.0.1 as the address
  to send.
