# MAZEBOUND v3.19.47 - Windows build

Unzip anywhere and run MAZEBOUND.exe. Keep the `assets` folder next to the exe; the intro cutscene
lives in `assets/cutscene` (480 frames plus the audio), so do not move or trim that folder.
Needs OpenGL 3.3. No install, no internet.

The game is called MAZEBOUND everywhere a player sees it now: window title, the title screen,
the menu, the version line, the exe, the zip and this readme. Only the GitHub repository keeps its
old name, so the links people already have still work.

It starts in fullscreen. PLAY goes straight to the mode screen: there is no first-run setup any
more. The game starts on the DEFAULT preset, and every option the old five-step wizard covered
(graphics, effects, controls, gameplay, audio) is in SETTINGS, which you reach from the main menu.

## What is new in v3.19.25

- The difficulty card is back to the plain hunter count: "3 monsters", "4 monsters", "5 monsters".
  v3.19.24 also printed the roster there ("SLIME SKEL BAT") and that was too much text on the card,
  so it is gone. The hunters themselves are unchanged, and the FASTEST chip still reads the fastest
  hunter in the roster.

## What is new in v3.19.24

- Every difficulty has its own hunters now, fixed, instead of one kind picked by how hard it is:
  - EASY, NORMAL and HARD: slime, skeleton, bat.
  - NIGHTMARE: slime, skeleton, bat, bat.
  - HELL: slime, skeleton, skeleton, bat, bat.
  The difficulty card still shows the plain hunter count. The FASTEST chip reads the fastest hunter
  in that roster, not the difficulty's base speed.
- Each kind has its own body, its own speed and its own senses on top of the difficulty numbers.
  - The slime is slow: 0.60 of the difficulty speed, and sees 0.85 as far.
  - The skeleton is dim: it sees 0.75 as far, and it gives up 0.30 of the usual time after it
    loses sight, so turning a corner shakes it.
  - The bat is quick, 1.08 of the difficulty speed, but it hunts on movement: crouch and hold
    still and it looks straight through you.

## What is new in v3.19.23

- The battery, the ULTRAFLASH and the egg timer are rebuilt. All three were too plain to read as
  what they are, so each is now an object made of parts, still low poly:
  - battery, 432 triangles in 4 parts: one clean cylinder, a darker label band, a cap rim and a
    terminal on top;
  - ULTRAFLASH, 900 triangles in 3 parts: a gripped body with two finger rings, a flared reflector
    dish and a bulb in the middle of it;
  - egg timer, 684 triangles in 6 parts: the body, two rings round it, a dial face on top and the
    knob to turn it.
- No first-run setup. The five-step wizard that ran the first time you pressed PLAY is gone; PLAY
  now goes straight to the mode screen. The DEFAULT preset and the whole settings menu are
  unchanged, so nothing the wizard set is out of reach.

## What is new in v3.19.22

- Every item is its own 3D object now. Before, whatever you found inside a piece of furniture was
  drawn as a glowing cube, the same cube in five colours. The battery and the energy can now use
  their own model files, and the bottle, the ULTRAFLASH and the egg timer have new meshes built
  into the game: 324, 324 and 320 triangles, low poly on purpose for older cards. You can walk
  round each one and it reads as a bottle, a torch and a timer, not a cube.

## What is new in v3.19.21

- More of the sounds are real recordings now, and two things that made no sound at all make one.
- The egg timer rings a real recorded bell instead of the synthesised trill.
- The ultra flash has a sound: a recorded metal snap as the burst goes off. It had none before.
- A thrown bottle or can now clatters on a real recording when it hits the floor, instead of
  landing silently.
- The footstep set from v3.19.20 is unchanged.

## What is new in v3.19.20

- The footsteps are new. The old set was six short taps, about a tenth of a second each, which is
  why they sounded like clicking rather than walking. They are replaced with six real recorded
  stone-floor steps by Fantozzi, CC0, about a third of a second each, trimmed and levelled, so a
  step has a heel, a scuff and a tail instead of a click. Left and right takes alternate, so the
  pack has six different steps in it.
- The pitch jitter between steps is smaller now, so the steps keep their own sound instead of
  wobbling up and down.

## What is new in v3.19.19

- The ULTRA FLASH works on the hunters now. It used to put them into their search state, but the
  very next frame the hunter could still see you and went straight back to the chase, so it looked
  like nothing happened. Now the flash blinds them: for 5 seconds a hunter caught in it stands
  exactly where it is, cannot see, cannot hear a noise, and cannot catch you. After the 5 seconds it
  comes back and picks up where it was.
- The flash itself is a real burst now. The whole room is lit by it, the frame blows out and rolls
  off to white instead of clipping, there is a hot core, a halo and light rays across the screen,
  and a violet afterglow that stays in the eye for a moment. Before it was two flat purple sheets.
- Hunters are frozen in their idle pose while blinded, so it reads as blinded, not as standing still
  mid-stride.

## What is new in v3.19.18

- There is an intro cutscene now. Choose KEYS on the menu and press ENTER MAZEBOUND and a 20 second
  clip plays before the maze: the player walks, walks through a wall, drops into the dark, hits the
  floor with a white flash, gets up, walks on, bends down and picks up the lamp. Then the game starts
  at the normal spawn. STORY mode goes straight into the maze as before.
- Any key, any mouse click or ESC skips it, and the maze starts at once.
- The frames are decoded on a background thread and uploaded one at a time, so the picture keeps
  playing instead of freezing. The sound is the WAV in `assets/cutscene/audio` and it drives the
  timing; if the audio cannot start the clip still runs on the system clock.
- If `assets/cutscene` is missing the game skips the cutscene and goes straight into the maze.

## What is new in v3.19.17

- QUALITY PRESET has two arrows either side of its name in GRAPHICS. Click `<` or `>` to step
  through the five presets; it wraps round at either end. The arrow keys on the keyboard do the
  same when that row is selected.

## What is new in v3.19.16

- The furniture search crash is fixed. Searching a piece that had nothing in it read past the end
  of the item name table (index -1). It crashed now and then, depending on what happened to be in
  memory. That is the "sometimes" crash. An empty piece now opens and says NOTHING IN THIS ONE.
- A full pack no longer opens a piece and eats what was in it. With all four slots taken the search
  is refused with THE PACK IS FULL, the piece stays shut and the item stays inside.
- The egg timer rings. A real bell, synthesised, 1.6 s, once, when the fuse runs out.
- Getting under a bed is one left click. No crouch step first.
- The pack bar is smaller: 58 px slots instead of 74, and the five names on it are short
  (BATTERY, BOTTLE, FLASH, TIMER, ENERGY) so they still fit and stay readable.
- DEFAULT is the default preset now: render scale 40%, view distance 60 m, brightness 50%.
- DEVICE SIZE and POWER BAR SIZE moved out of GAMEPLAY into GRAPHICS, where the other HUD sizes are.
- If the game ever does stop hard, it writes MAZEBOUND-crash.log next to the exe, one line per
  step, flushed as it goes, and the window stays open showing the path instead of vanishing. The
  last lines name the seed, the room, the last action and the pack. Send that file and it can be
  fixed without guessing.

## Controls

W A S D      move
SHIFT        run (there is no stamina limit: you can run as long as you like)
CTRL         crouch
SPACE        jump
Q / E        peek left / right
F            torch
LEFT CLICK   interact with whatever the crosshair is on (notes, keys, furniture, the gate, a bed:
             one click gets you under a bed, another gets you out)
RIGHT CLICK  use the item in the selected slot (a battery feeds the lamp, an energy can is
             drunk, the ultraflash fires, the bottle is thrown, the egg timer is set down).
             With an empty slot it throws a can.
TAB          raise / put away the handheld device (its size is a setting)
C            zoom in while held (about 2.2x over 1.1 s, and the mouse slows with it)
1 2 3 4      pick a pack slot (the wheel cycles them too; the bar is drawn inside the picture,
             so the grain, the wobble and the scanlines go over it too)
ESC          pause

## The gate

There is no code any more. There are 12 keys in the maze. Look at one, left click to put it in
your pack, then stand at the gate and right click: the key flies into the lock and turns. The last
one opens the door. The device (TAB) shows how many you carry and how many are already in the lock,
and the cells around you. You are the white arrow, which points the way you are looking; the hunters
are red dots, the keys are yellow dots and the way out is the green square. A key or the exit only
appears once it is inside the window around you.

The device header reads, left to right: a danger flag (a dim ring when nothing is hunting you, a
bright pulsing one when something is), the keys in your pack with the number the run needs under it,
and the noise meter, which shows how loud you were a moment ago.

## The pack and the furniture

Four slots at the bottom of the screen, numbered 1 to 4. Search the furniture to fill them.

Every big room holds ten pieces of furniture: a filing cabinet, a desk, a bookshelf, a wardrobe or
a bed. Exactly two of them hold something; the other eight are empty, and that is the point, you
have to open them to find out. They always start closed. Stand close and look at one and the game
offers SEARCH: left click and a short bar fills, then the piece opens and whatever was inside goes
into the first free slot. Searching is not silent. Walking away cancels it. A piece stays open once
searched, so an open piece is an empty one, and a room refills a minute after you have taken
everything out of it, but never while you are standing in that room.

There are no batteries lying on the floor any more. The lamp is fed out of the furniture, so if you
are running low you have to open things to find one.

## The bed

A bed is not searched. Crouch (CTRL) and look at it, then left click, and you slide under it: the
camera drops to the floor and you see the room from under the frame, between the legs. Nothing can
see you under there, and a hunter that was already chasing you keeps running to where it last saw
you and then searches around that spot for a few seconds instead of instantly forgetting. What it
can do is hear you get under: it is as loud as opening a drawer. And if a hunter comes right up to
the bed you are under, the breathing starts: hold the jump key to hold your breath, and if it hears
you breathe you are caught. Left click again to slide back out. You cannot move at all while you are
under, so getting out is a decision, not a dodge.

What is inside:

- BATTERY      tops up the torch.
- ENERGY CAN   one minute at about 1.5x speed.
- ULTRAFLASH   one use, gone from the slot after it fires: a purple flash that blinds every hunter
               within about 18 m and puts it off your trail for four seconds.
- DISTRACTION BOTTLE  throw it and it pulls hunters within about 14 m to where it lands.
- EGG TIMER    put it down, it rings after 30 seconds and pulls hunters within about 16 m to it.

Right click uses whatever is in the selected slot. Throwables are thrown, the rest take effect at once.
At the gate, left click turns a key in the lock: there is nothing else to press there.

## Notifications

They come up one at a time in the top right corner. The same message twice does not print twice:
the line stays and counts, CHARGE TOPPED UP X2, X3 and so on. A different message waits its turn
behind the one on screen, so a burst of events cannot cover the picture.

## Settings

Every row edits a pending copy. Nothing takes effect until APPLY at the bottom of the panel; BACK
or ESC throws the edits away, RESET puts the pending copy back to defaults, APPLY commits and saves
to settings.cfg next to the exe. GAMEPLAY > DEVICE SIZE resizes the handheld from 70% to 160%, 100%
being the size it has always been. The charge now lives on the handheld device (TAB): the top row
of the panel is the noise meter, the key counter and the danger flag, the row under it is the
power bar, and the map is under that. GAMEPLAY > POWER BAR SIZE sets how thick that bar is,
60% to 200%. GUI SCALE is AUTO by default and follows the window height: 150% at
1080p and above, 100% at 720p, 90% at 480p, 85% at 360p, 75% below that; pick it by hand if you
want something else. The QUALITY PRESET moves render scale, view distance and effects only: it
does not touch the field of view, which has its own row and defaults to 70 degrees.

The presets are LOW, MEDIUM, HIGH, ULTRA and DEFAULT. DEFAULT is the one to pick when something
looks wrong or runs badly: it puts every option back to how the game ships and then sets render
scale 40%, view distance 60 m and brightness 50%, which is the lightest of the five.

Every control is rebindable in SETTINGS > CONTROLS, including the ones that used to be fixed:
ZOOM, the HANDHELD DEVICE key and the four SLOT keys are all in the list now, next to the old
ones. The device footer prints whatever key you bound, not the letter it used to be.

The main menu is PLAY, SETTINGS, QUIT. The Controls button is gone (controls live in
SETTINGS > CONTROLS, where you can rebind them) and the best-time line is gone too.

## Assets

All models and textures are CC0; licences are in `assets/models/LICENSE-*.txt` and
`assets/textures/`. The zoom sound is a real recording, also CC0: "Zoom Camera" by sheepfilms,
freesound.org/people/sheepfilms/sounds/154795/, trimmed to the lens motor run; source, licence and
the exact processing are in `assets/CREDITS-zoom.txt`. The one exception to CC0 is the font,
`assets/font.ttf` (Liberation Sans, SIL Open Font License 1.1), see `assets/LICENSE-font.txt`.

--------------------------------------------------------------------------
WHAT CHANGED IN v3.19.47

The HOST screen now shows a second address, under the tunnel one: the machine's address on the local
network, with a COPY WIFI ADDRESS button. Two machines on the same router reach each other by that
address with no tunnel and no Cloudflare in the middle, which also means the rate limit that blocks
new tunnels cannot stop a game in the same house. The game already listened on every interface; what
was missing was showing you where to point the other player.

The version line in the bottom corner of the title screen has been saying v3.19.38 since that build.
It says v3.19.47 now.

--------------------------------------------------------------------------
WHAT CHANGED IN v3.19.46

The lamp the other player carries no longer burns a white hole in the picture. It was drawn at
4.2 times brightness, which clipped every colour channel to 255, so at three metres it showed as a
pure-white rectangle about 10 by 13 pixels sitting at his hip. It is now held to the same ceiling as
his body, so it reads as a warm block you can still spot down a dark corridor.

His body is lit but shaded, never clipped to white: the fill light covers him head to foot out to
about 15 metres and fades out smoothly rather than cutting off, and the torch still wins when it
lands on him. The pack slot bar sits along the bottom of the screen, out of the centre column where
the other player stands.

--------------------------------------------------------------------------
ONLINE MENU (v3.19.45)

The game can now host and join by itself, without the .bat files or a console window.

  MAIN MENU > ONLINE > HOST. The game starts cloudflared (cloudflared.exe must sit next to
  MAZEBOUND.exe, it is in this zip) and waits for it to answer. When it does, the address appears
  in a box on screen, large, with COPY ADDRESS under it. Send that line to your friend and press
  ENTER (or START PLAYING) to drop into the maze. The tunnel stays up for as long as the game runs
  and is killed when the game exits, including on a crash of the window: nothing is left running.

  The host starts serving the moment the address appears, not when you press START PLAYING. Your
  friend can join while you are still reading the address off the screen, and you walk in when you
  are ready.

  MAIN MENU > ONLINE > JOIN. Type the address your friend sent (or paste it with Ctrl+V) into the
  field, then press ENTER. The screen stays up while the game connects and tells you what happened:
  "the address did not resolve", "the other side did not answer", or "the tunnel answered, but the
  game was not there". Nothing is taken away: the address stays in the field, so you can fix a typo
  and press ENTER again without going back to the main menu.

  IF THE TUNNEL DOES NOT COME UP. Cloudflare limits how many new quick tunnels one connection may
  make, and says so with a 429. The game names that on screen, waits 20 seconds and tries again on
  its own, three tries. After that it tells you to wait a minute and press ENTER to try again. The
  limit clears on its own; nothing is wrong with the game or with the internet.

  The old host.bat / join.bat / tunnel.bat still work exactly as before if you prefer them.

--------------------------------------------------------------------------
CO-OP (v3.19.45)

Two copies of the game can share one maze. The host runs the world and the second player joins it:
same maze, same keys, same hunters, same drawers. Each player sees the other's body moving. Every
position and every change in the world is decided by the host - the second player only asks.

  WHAT IS SHARED NOW. Walking and looking. Taking a key. Searching a drawer, and the item goes into
  the pack of the player who searched it. Turning keys in the lock, and the door opening when the
  last one turns. The ultra flash, which blinds the hunters for the whole session. A thrown bottle or
  a set egg timer, whose noise pulls the hunters for everyone. Being caught: the host decides it for
  both players. Reaching the exit: there is one door, so there is one win - when the host's run ends
  won, the other player's screen ends won too.

  WHAT IS NOT SHARED YET. Notes and the map are still each player's own. The energy can and the
  battery charge only change the player who uses them, which is what they are for. There is no
  lobby, no chat and no reconnect. The other player is drawn as five
  plain boxes and a lamp, not as a model - that is only so you can see him in the dark.

HOW TO TRY IT ON ONE PC
Double-click host.bat, then double-click join.bat and press Enter when it asks for the host address
(blank means this PC). Two windows open: the first hosts the room, the second joins it. A host starts
inside the maze straight away, because a host sitting at the menu cannot answer a player who joins.

HOW TO TRY IT ON TWO PCS ON THE SAME WIFI
Run host.bat on the first PC. It listens on every network interface, so Windows will ask once whether
to allow the game through the firewall - say yes for private networks. Then find that PC's local IP
address (ipconfig, the IPv4 Address line, something like 192.168.1.23) and type it into join.bat on
the second PC. Both PCs need this same build.

By hand, without the bat files:
    MAZEBOUND.exe --net-host 47101 --net-any --room MAZE
    MAZEBOUND.exe --net-connect 192.168.1.23:47101 --room MAZE
--net-any is what opens the host to the local network. Without it the host only listens on its own
machine, which is the default and the safe one. The room code has to match or the host refuses the
join.

HOW TO PLAY OVER THE INTERNET
Double-click tunnel.bat on the host PC. It starts the game as host, opens a free Cloudflare tunnel
(cloudflared.exe is in this folder), prints one address like wss://xxxx.trycloudflare.com, and then checks
the tunnel by sending a second copy of the game through it. It ends with TUNNEL OK or TUNNEL FAILED and
writes the result into selftest.txt next to the exe. The check runs as a hidden copy of the game - no
window, no sound, no drawing - so the game window it starts first is the only one you see, and the one
to keep open. A failure now names which of three things went wrong: the address did not resolve, the
tunnel refused the connection, or the tunnel was open but the game did not answer. That file now holds four lines when the check
fails: the verdict, whether the local host was listening on its port, whether the game's own server
answered a WebSocket upgrade on that port from this PC (the LOCALWS line - if that says yes, the game is
fine and the fault is in the tunnel), and the exact request that was sent (the Host line included) with
the raw answer that came back: the HTTP status, the headers and the body. The game's own server log
and cloudflared's own log lines are appended under that: hostlog.txt records every accept with its
peer, the bytes of every handshake read, and the reason every connection closed - including a line for
any connection the game closed without answering, with the request it was sent. A failure is diagnosable from that file alone. Leave the window open while you play; closing
it ends the tunnel. Send your friend that whole line, wss:// and all. Your friend runs join.bat and
pastes it as it is: join.bat keeps a full address exactly as given, and only adds the WiFi port to a
bare WiFi address.

The address is different every time you run tunnel.bat. Nothing about your PC is exposed except that
one address while the window is open, and the room code (MAZE) is still the only thing standing between
a stranger who has the address and your game.

By hand, over the internet:
    cloudflared.exe tunnel --url http://127.0.0.1:47101
    MAZEBOUND.exe --net-host 47101 --room MAZE
    MAZEBOUND.exe --net-connect wss://xxxx.trycloudflare.com --room MAZE
--net-connect also still takes a plain address, so the same build plays on WiFi and over the internet.

--net-ca FILE adds an extra certificate authority to the ones the game already trusts. It only ever
adds trust, never removes it, and it exists so a TLS failure can be reproduced on a PC when a tunnel
misbehaves. You will not need it for a normal game.

The internet path speaks TLS to Cloudflare and checks the certificate and the hostname; there is no
way to switch that check off.

Started without those flags, the game is exactly the single-player game as before: the network code
does nothing at all.

  The network side has been tested on the Linux build of this same source. The Windows exe has not
  been run with two players yet. What the two windows prove on your PC is the connection and the
  shared world. If something misbehaves, it will be the co-op path, not the single-player game.
