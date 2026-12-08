MAZEBOUND intro cutscene - 20 second noclip/fall animation
===========================================================

Layout
------
cutscene/
  frames/
    frame_0001.jpg ... frame_0480.jpg    480 frames, numbered 1-based, 4 digits
  audio/
    intro.wav                            one file, whole cutscene audio
  README.txt                             this file

Specs
-----
Video:      640 x 360, 24 fps, 20.000 s exactly (480 frames / 24)
            JPEG, quality ~90 (ffmpeg -q:v 3), 4:2:0 chroma, baseline
            average frame 19.7 KB, whole sequence 9.2 MB
Audio:      WAV, PCM signed 16-bit little-endian, mono, 44100 Hz, 20.000 s
            1.69 MB
Total:      10.9 MB (plus a few KB for this file)

Why this format
---------------
JPEG because the project already links stb_image (cpp/stb_image_impl.cpp), so
stbi_load decodes each frame with no new dependency. WAV because it needs no
decoder at all: skip the 44-byte RIFF header, then the rest is raw int16
samples at 44100 Hz mono.

Resolution and rate are picked for the target machine (Core 2 Duo, GeForce
210): 640x360 is 0.23 MP per frame, roughly 17 ms of stb_image decode on that
class of CPU, so a 24 fps cutscene uses under half of one core and leaves room
for the game. 960x540 would triple the decode cost; a 960x540 / 30 fps /
JPEG q70 variant of the same animation is 11.9 MB if you ever want it.

Playback
--------
Frames are independent, so decode ahead of the playhead on a worker thread and
keep a small ring buffer (8-16 frames is plenty at 360p) rather than decoding
on the frame you draw. Play intro.wav from the start at the same moment frame 1
is shown; both are exactly 20.000 s.

Timing cues (seconds, from the start)
-------------------------------------
0.00  walking in the maze, camera trailing him
4.20  glitch, he noclips through the floor
5.40  void, then the maze seen from above
6.60  first person fall
13.20 impact: white flash frame, next frame is the camera on the floor
13.20 shake, ring and impact sound all start on this exact frame
14.30 he pushes himself up
15.70 he walks to the camera
16.90 he bends over the lens
18.10 hand grabs the camera
18.75 lifted, he is holding it
19.60 fade to black, 20.00 end

Source
------
Rendered from the same 600-frame 1280x720 30 fps master as the WhatsApp video
(noclip3.mp4). Frames were scaled with Lanczos and lightly denoised
(hqdn3d 1.5:1:2:1) before JPEG so the film grain does not waste bitrate.
All geometry, animation and audio are generated; no third-party assets.
