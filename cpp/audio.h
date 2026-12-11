// THE MAZE - audio. Procedurally synthesised, so the exe needs no audio files.
// If a CC0 clip is present in assets/audio it is used for that cue instead.
#pragma once

struct Audio {
  bool ok = false;
  bool muted = false;
  void init(const char* assetDir);
  void shutdown();
  void footstep(int mode = 0, float speed = 0.0f);   // 0 walk, 1 run, 2 crouch; speed in m/s for the rate
  bool dumpFootsteps(const char* path);   // writes a wav with three walk, three run and three crouch steps
  bool dumpCues(const char* path);        // writes one hit of every other cue, for a listen and a measurement
  void zoom();                   // the lens motor, one whirr per zoom in or out
  void ring();                   // the egg timer going off
  void flashBurst();             // the snap of the ultra flash
  void clatter();                // a thrown bottle or can hitting the floor
  int ringCount() const { return g_ringCount; }   // how many times it has gone off this run
  bool dumpRing(const char* path);
  static int g_ringCount;   // offline render of the ring, for a listen and a measurement
  void key();
  void door();
  void win();
  void lose();
  void creak();                 // distant wooden creak, an ambient event
  void drip();                  // distant water drip, an ambient event
  void breath(float rate);      // a single breath; rate < 1 for the hunter
  // a hunter you can hear before you see it: panned by direction, quieter and duller with
  // distance, duller again through a wall (occl 0 clear line, 1 behind a wall)
  void hunterStep(float dist, float pan, float occl);
  void hunterBreath(float dist, float pan, float occl);
  float hunterStepGain(float dist, float occl) const;
  float hunterStepCutoff(float dist, float occl) const;
  bool dumpHunter(const char* path);   // offline stereo render of the hunter cues, for measurement
  void loadAssets(const char* assetDir);   // wavs only, no device (headless verification)
  void setTension(float t);     // 0..1 - growl + heartbeat intensity
  void update(float dt);
  void toggleMute() { muted = !muted; if(muted) setTension(0); }
  void setVolumes(int master, int sfx, int mon);
  // ---- the intro cutscene's audio: one long clip, playhead readable for picture sync
  bool movieLoad(const char* wavPath);
  void moviePlay();
  void movieStop();
  float movieTime() const;        // seconds into the clip, -1 when it is not playing
  float movieLength() const;
  bool movieReady() const;
  void renderMovieTest(int frames, float sr, float* outRms, float* outPeak);
  void test();
  float tension = 0.0f;
  float heartT = 0.0f;
};
