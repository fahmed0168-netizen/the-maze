// THE MAZE - audio.cpp
// CC0 WAV clips from assets/audio are used where they exist (footstep, key chime, growl,
// win, lose); anything missing falls back to a cue synthesised in code. miniaudio does the
// output only - the mixer and the synthesis are here.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "audio.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <atomic>

enum Cue { CUE_FOOT = 0, CUE_KEY, CUE_DOOR, CUE_WIN, CUE_LOSE, CUE_HEART, CUE_GROWL, CUE_AMBIENCE,
            CUE_CREAK, CUE_DRIP, CUE_BREATH, CUE_STEP_WALK, CUE_STEP_RUN, CUE_STEP_CROUCH, CUE_ZOOM,
            CUE_RING, CUE_FLASH, CUE_CLATTER, CUE_COUNT };
enum { SMP_FOOT = 0, SMP_KEY, SMP_GROWL, SMP_WIN, SMP_LOSE, SMP_MONSTER, SMP_HEART, SMP_BREATH,
            SMP_DOOR, SMP_CREAK, SMP_DRIP, SMP_AMBIENCE, SMP_ZOOM,
            SMP_RING, SMP_FLASH, SMP_CLATTER, SMP_COUNT };

struct Sample {
  std::vector<float> pcm;
  float rate = 44100.0f;
  bool ok = false;
};

static Sample g_smp[SMP_COUNT];
// the intro cutscene's audio: one long clip, played on its own voice, with its playhead readable
// from the main thread so the picture can follow the sound instead of a separate clock
static Sample g_movie;
static std::atomic<float> g_moviePos{-1.0f};
static std::atomic<bool> g_movieOn{false};
static std::vector<Sample> g_steps;   // the CC0 stone steps: the hunters walk on these
// his own footsteps, sliced one step per file at build time and packed into one bank per take
static std::vector<Sample> g_stepsWalk, g_stepsRun, g_stepsCrouch;
static int g_lastWalk = -1, g_lastRun = -1, g_lastCrouch = -1;

// ---------------------------------------------------------------- the footstep banks
// One file per take holds every footstep he recorded: "MZST", version, sample rate, count, then a
// pair of (offset, length) in samples per step, then the 16-bit PCM. Slicing lives in the build, so
// the game only has to read three small files and pick one step at a time.
static bool loadSliceBank(const std::string& path, std::vector<Sample>& out){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  unsigned char h[20];
  if(fread(h, 1, 20, f) != 20 || memcmp(h, "MZST", 4)){ fclose(f); return false; }
  unsigned rate  = h[8]  | (h[9] << 8)  | (h[10] << 16) | ((unsigned)h[11] << 24);
  unsigned count = h[12] | (h[13] << 8) | (h[14] << 16) | ((unsigned)h[15] << 24);
  if(count == 0 || count > 4096 || rate < 8000 || rate > 96000){ fclose(f); return false; }
  std::vector<unsigned> off(count), len(count);
  for(unsigned i = 0; i < count; i++){
    unsigned char e[8];
    if(fread(e, 1, 8, f) != 8){ fclose(f); return false; }
    off[i] = e[0] | (e[1] << 8) | (e[2] << 16) | ((unsigned)e[3] << 24);
    len[i] = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
  }
  long dataStart = ftell(f);
  fseek(f, 0, SEEK_END);
  long end = ftell(f);
  fseek(f, dataStart, SEEK_SET);
  size_t total = (size_t)(end - dataStart) / 2;
  std::vector<short> pcm(total);
  size_t got = fread(pcm.data(), 2, total, f);
  fclose(f);
  if(got < total) total = got;
  out.clear();
  for(unsigned i = 0; i < count; i++){
    if((size_t)off[i] + len[i] > total) continue;
    Sample s;
    s.rate = (float)rate;
    s.pcm.resize(len[i]);
    for(unsigned k = 0; k < len[i]; k++) s.pcm[k] = (float)pcm[off[i] + k] / 32768.0f;
    s.ok = len[i] > 0;
    if(s.ok) out.push_back(std::move(s));
  }
  return !out.empty();
}

// never the same take twice in a row: with his own feet the variation is the point
static int pickSlice(const std::vector<Sample>& bank, int& last){
  int n = (int)bank.size();
  if(n <= 0) return -1;
  if(n == 1) return 0;
  int i = rand() % n;
  if(i == last) i = (i + 1 + rand() % (n - 1)) % n;
  last = i;
  return i;
}

// ---------------------------------------------------------------- wav loading
static bool loadWav(const std::string& path, Sample& s){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  unsigned char hdr[12];
  if(fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)){ fclose(f); return false; }
  int channels = 1, bits = 16;
  unsigned rate = 44100;
  std::vector<unsigned char> data;
  while(true){
    unsigned char ch[8];
    if(fread(ch, 1, 8, f) != 8) break;
    unsigned sz = ch[4] | (ch[5] << 8) | (ch[6] << 16) | ((unsigned)ch[7] << 24);
    if(!memcmp(ch, "fmt ", 4)){
      std::vector<unsigned char> fmt(sz);
      if(fread(fmt.data(), 1, sz, f) != sz) break;
      if(sz >= 16){
        channels = fmt[2] | (fmt[3] << 8);
        rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | ((unsigned)fmt[7] << 24);
        bits = fmt[14] | (fmt[15] << 8);
      }
    } else if(!memcmp(ch, "data", 4)){
      data.resize(sz);
      size_t got = fread(data.data(), 1, sz, f);
      data.resize(got);
      break;
    } else {
      fseek(f, (long)sz + (sz & 1), SEEK_CUR);
    }
  }
  fclose(f);
  if(data.empty() || bits != 16) return false;
  size_t frames = data.size() / (2 * channels);
  s.pcm.resize(frames);
  const short* p = (const short*)data.data();
  for(size_t i = 0; i < frames; i++){
    int acc = 0;
    for(int c = 0; c < channels; c++) acc += p[i * channels + c];
    s.pcm[i] = (float)acc / (32768.0f * channels);
  }
  s.rate = (float)rate;
  s.ok = frames > 0;
  return s.ok;
}

// ---------------------------------------------------------------- voices
struct Voice {
  bool active = false;
  int cue = 0;
  float t = 0, dur = 0, vol = 1;
  unsigned int seed = 1;
  float lp = 0, lp2 = 0;
  const Sample* smp = nullptr;
  float pos = 0, rate = 1.0f;
  bool loop = false;
  float lpc = 1.0f, lpS = 0.0f;   // one-pole lowpass on a sample (a crouched step is muffled)
  float pan = 0.0f;               // -1 hard left .. +1 hard right, equal power, unity at centre
};
static Voice g_movieVoice;         // the cutscene's own voice, outside the cue pool

static const int MAXV = 24;
static Voice g_v[MAXV];
static ma_device g_dev;
static bool g_devOk = false;
static float g_sr = 48000.0f;
static float g_ambVol = 0.0f;
static float g_master = 0.70f, g_sfx = 0.85f, g_mon = 1.00f;
static std::string g_dir;

static inline float frand(unsigned int& s){
  s = s * 1664525u + 1013904223u;
  return (float)((s >> 8) & 0xffffff) / 8388608.0f - 1.0f;
}

static Voice* allocVoice(int cue){
  for(int i = 0; i < MAXV; i++) if(!g_v[i].active){ g_v[i] = Voice(); g_v[i].active = true; g_v[i].cue = cue; g_v[i].seed = 12345u + i * 7919u; return &g_v[i]; }
  int best = 0; float bt = -1;
  for(int i = 0; i < MAXV; i++) if(g_v[i].t > bt){ bt = g_v[i].t; best = i; }
  g_v[best] = Voice(); g_v[best].active = true; g_v[best].cue = cue; return &g_v[best];
}

static float synth(Voice& v, float dt){
  float t = v.t;
  switch(v.cue){
    case CUE_FOOT: {
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.22f;
      return v.lp * std::exp(-t * 42.0f) * 0.55f;
    }
    case CUE_STEP_WALK: {
      // a heel on a hard floor: a sharp click first, then the body of the step, then the thud
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.62f;
      float hiss = n - v.lp;                       // highpassed: the hard edge, not dirt
      float click = hiss * std::exp(-t * 170.0f) * 0.95f;
      float ring = std::sin(6.2831853f * 2600.0f * t) * std::exp(-t * 190.0f) * 0.30f;
      float body = v.lp * std::exp(-t * 55.0f) * 0.42f;
      float thud = std::sin(6.2831853f * 128.0f * t) * std::exp(-t * 34.0f) * 0.45f;
      return (click + ring + body + thud) * 0.62f;
    }
    case CUE_STEP_RUN: {
      // the same floor, hit harder: more click, a deeper thud, a short ring-out
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.70f;
      float hiss = n - v.lp;
      float click = hiss * std::exp(-t * 140.0f) * 1.10f;
      float ring = std::sin(6.2831853f * 2150.0f * t) * std::exp(-t * 150.0f) * 0.34f;
      float body = v.lp * std::exp(-t * 40.0f) * 0.50f;
      float thud = std::sin(6.2831853f * 104.0f * t) * std::exp(-t * 26.0f) * 0.70f;
      v.lp2 += (hiss - v.lp2) * 0.06f;
      float tail = v.lp2 * std::exp(-t * 22.0f) * 0.55f;
      return (click + ring + body + thud + tail) * 0.66f;
    }
    case CUE_STEP_CROUCH: {
      // careful on the same floor: the click is there but soft, no thud
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.50f;
      float hiss = n - v.lp;
      float click = hiss * std::exp(-t * 220.0f) * 0.34f;
      float body = v.lp * std::exp(-t * 80.0f) * 0.20f;
      return (click + body) * 0.55f;
    }
    case CUE_ZOOM: {
      // a camera servo: a motor hum that climbs as the lens runs out, plus a little gear chatter.
      // synthesised like every other cue in this file, so there is no recording and no licence.
      float f = 210.0f + 330.0f * std::fmin(1.0f, t / 0.26f);
      float hum = std::sin(6.2831853f * f * t) * 0.55f + std::sin(6.2831853f * f * 2.02f * t) * 0.22f;
      float chatter = std::sin(6.2831853f * 46.0f * t) * 0.16f;
      float env = (t < 0.04f) ? t / 0.04f : std::exp(-(t - 0.04f) * 2.6f);
      return (hum + chatter) * env * 0.26f;
    }
    case CUE_FLASH: case CUE_CLATTER: return 0.0f;   // no clip, no sound: these are recordings only
    case CUE_RING: {
      // an egg timer ringing: a mechanical bell trilled at about 22 Hz, two partials, and it
      // stops dead at 1.6 s. Synthesised, like the rest of the cues in this file.
      float trill = 0.5f + 0.5f * std::sin(6.2831853f * 22.0f * t);
      float bell = std::sin(6.2831853f * 2480.0f * t) * 0.55f + std::sin(6.2831853f * 3720.0f * t) * 0.30f;
      float body = std::sin(6.2831853f * 1240.0f * t) * 0.22f;
      float env = (t < 0.02f) ? t / 0.02f : ((t > 1.55f) ? std::max(0.0f, 1.0f - (t - 1.55f) / 0.05f) : 1.0f);
      return (bell + body) * (0.35f + 0.65f * trill) * env * 0.55f;
    }
    case CUE_KEY: {
      float a = std::sin(6.2831853f * 880.0f * t) + 0.6f * std::sin(6.2831853f * 1320.0f * t);
      return a * std::exp(-t * 5.5f) * 0.30f;
    }
    case CUE_DOOR: {
      float a = std::sin(6.2831853f * 62.0f * t) + 0.5f * std::sin(6.2831853f * 97.0f * t);
      return a * std::exp(-t * 1.6f) * 0.35f;
    }
    case CUE_WIN: {
      static const float notes[4] = { 523.25f, 659.25f, 783.99f, 1046.5f };
      int idx = (int)(t / 0.16f); if(idx > 3) idx = 3;
      float lt = t - idx * 0.16f;
      return std::sin(6.2831853f * notes[idx] * lt) * std::exp(-lt * 4.0f) * 0.26f;
    }
    case CUE_LOSE: {
      float f = 220.0f - 130.0f * std::fmin(1.0f, t / 1.1f);
      float a = std::sin(6.2831853f * f * t) * (0.7f + 0.3f * std::sin(6.2831853f * 7.0f * t));
      return a * std::exp(-t * 1.4f) * 0.32f;
    }
    case CUE_HEART: {
      float a = std::sin(6.2831853f * 52.0f * t) * std::exp(-t * 16.0f);
      float b = (t > 0.20f) ? std::sin(6.2831853f * 46.0f * (t - 0.20f)) * std::exp(-(t - 0.20f) * 18.0f) : 0.0f;
      return (a + 0.7f * b) * 0.42f;
    }
    case CUE_GROWL: {
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.06f;
      v.lp2 += (v.lp - v.lp2) * 0.06f;
      float body = std::sin(6.2831853f * 78.0f * t + 2.0f * std::sin(6.2831853f * 3.1f * t));
      return (v.lp2 * 1.6f + body * 0.35f) * 0.5f;
    }
    case CUE_CREAK: {
      // a low wooden groan: filtered noise with a slow wobble, long decay
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.010f;
      float wob = 0.6f + 0.4f * std::sin(6.2831853f * 2.3f * t + 1.1f);
      float body = std::sin(6.2831853f * 44.0f * t + 0.7f * std::sin(6.2831853f * 1.7f * t));
      return (v.lp * 1.2f + body * 0.25f) * wob * std::exp(-t * 1.1f) * 0.30f;
    }
    case CUE_DRIP: {
      // a small high plink with a short tail
      float a = std::sin(6.2831853f * 1420.0f * t) * std::exp(-t * 34.0f);
      float b = std::sin(6.2831853f * 940.0f * t) * std::exp(-t * 18.0f) * 0.4f;
      return (a + b) * 0.26f;
    }
    case CUE_BREATH: {
      // one breath: a soft rush of air in, then out
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.035f;
      float air = n - v.lp;                       // keep the hiss, drop the rumble
      float env;
      if(t < 0.55f) env = std::sin(3.14159265f * (t / 0.55f) * 0.5f);
      else env = std::exp(-(t - 0.55f) * 3.4f);
      return air * env * 0.20f;
    }
    case CUE_AMBIENCE: {
      float n = frand(v.seed);
      v.lp += (n - v.lp) * 0.008f;
      float drone = std::sin(6.2831853f * 55.0f * t) * 0.5f + std::sin(6.2831853f * 82.5f * t) * 0.25f;
      float lfo = 0.6f + 0.4f * std::sin(6.2831853f * 0.07f * t);
      return (drone * 0.35f + v.lp * 0.5f) * lfo * 0.35f;
    }
  }
  (void)dt;
  return 0.0f;
}

// one sample of the movie voice. Shared by the device callback and the headless check, so the
// thing that is measured is the thing that plays.
static void movieSample(float& l, float& r, float sr){
  if(!g_movieVoice.active || !g_movieVoice.smp) return;
  Voice& vo = g_movieVoice;
  const std::vector<float>& pcm = vo.smp->pcm;
  size_t i0 = (size_t)vo.pos;
  if(i0 + 1 >= pcm.size()){
    vo.active = false; g_movieOn.store(false); g_moviePos.store(-1.0f); return;
  }
  float frac = vo.pos - (float)i0;
  float v = pcm[i0] * (1.0f - frac) + pcm[i0 + 1] * frac;
  vo.pos += vo.smp->rate / sr;
  float g = g_master * g_sfx * vo.vol;
  l += v * g; r += v * g;
  g_moviePos.store(vo.pos / vo.smp->rate);
}

static void dataCallback(ma_device* dev, void* out, const void* in, ma_uint32 frames){
  (void)dev; (void)in;
  float* o = (float*)out;
  float dt = 1.0f / g_sr;
  for(ma_uint32 i = 0; i < frames; i++){
    float sl = 0.0f, sr = 0.0f;
    for(int v = 0; v < MAXV; v++){
      Voice& vo = g_v[v];
      if(!vo.active) continue;
      float g = vo.vol;
      bool mon = (vo.cue == CUE_GROWL || vo.cue == CUE_HEART || vo.cue == CUE_AMBIENCE);
      g *= g_master * (mon ? g_mon : g_sfx);
      if(vo.loop) g *= g_ambVol;
      float val;
      if(vo.smp){
        const std::vector<float>& pcm = vo.smp->pcm;
        size_t i0 = (size_t)vo.pos;
        if(i0 + 1 >= pcm.size()){ if(vo.loop) vo.pos = 0; else { vo.active = false; continue; } i0 = 0; }
        float frac = vo.pos - (float)i0;
        val = pcm[i0] * (1.0f - frac) + pcm[i0 + 1] * frac;
        vo.pos += vo.rate * (vo.smp->rate / g_sr);
        if(vo.pos >= (float)pcm.size()){
          if(vo.loop) vo.pos = 0; else vo.active = false;
        }
      } else {
        val = synth(vo, dt);
      }
      if(vo.lpc < 1.0f){ vo.lpS += (val - vo.lpS) * vo.lpc; val = vo.lpS; }
      { float gv = val * g;
        sl += gv * std::sqrt(1.0f - vo.pan);
        sr += gv * std::sqrt(1.0f + vo.pan); }
      vo.t += dt;
      if(vo.loop){ if(vo.t > 1000.0f) vo.t = 0.0f; }
      else if(!vo.smp && vo.t > vo.dur){ vo.active = false; }
    }
    movieSample(sl, sr, g_sr);
    sl = sl / (1.0f + std::fabs(sl) * 0.4f);   // soft clip, per channel so panning survives it
    sr = sr / (1.0f + std::fabs(sr) * 0.4f);
    o[i * 2 + 0] = sl;
    o[i * 2 + 1] = sr;
  }
}

void Audio::loadAssets(const char* assetDir){
  g_dir = assetDir ? assetDir : "";
  if(!g_dir.empty() && g_dir.back() != '/' && g_dir.back() != '\\') g_dir += "/";
  loadWav(g_dir + "sfx-footstep.wav", g_smp[SMP_FOOT]);
  loadWav(g_dir + "sfx-collect_wpn.wav", g_smp[SMP_KEY]);
  loadWav(g_dir + "sfx-enemyhit.wav", g_smp[SMP_GROWL]);
  loadWav(g_dir + "sfx-1up.wav", g_smp[SMP_WIN]);
  loadWav(g_dir + "sfx-death_jingle.wav", g_smp[SMP_LOSE]);
  loadWav(g_dir + "sfx-monster.wav", g_smp[SMP_MONSTER]);
  loadWav(g_dir + "sfx-heartbeat.wav", g_smp[SMP_HEART]);
  loadWav(g_dir + "sfx-breath.wav", g_smp[SMP_BREATH]);
  loadWav(g_dir + "sfx-door.wav", g_smp[SMP_DOOR]);
  loadWav(g_dir + "sfx-creak.wav", g_smp[SMP_CREAK]);
  loadWav(g_dir + "sfx-drip.wav", g_smp[SMP_DRIP]);
  loadWav(g_dir + "sfx-ambience.wav", g_smp[SMP_AMBIENCE]);
  loadWav(g_dir + "sfx-zoom.wav", g_smp[SMP_ZOOM]);   // a real recorded lens motor, CC0: assets/CREDITS-zoom.txt
  // real recorded CC0 clips: assets/audio/CREDITS-sfx.txt
  loadWav(g_dir + "sfx-ring.wav", g_smp[SMP_RING]);
  loadWav(g_dir + "sfx-flash.wav", g_smp[SMP_FLASH]);
  loadWav(g_dir + "sfx-clatter.wav", g_smp[SMP_CLATTER]);
  {
    // CC0 recorded footsteps, six takes: see assets/CREDITS-steps.txt
    const char* stepNames[6] = { "steps/step1.wav", "steps/step2.wav", "steps/step3.wav",
                                 "steps/step4.wav", "steps/step5.wav", "steps/step6.wav" };
    for(int i = 0; i < 6; i++){
      Sample st;
      if(loadWav(g_dir + stepNames[i], st)) g_steps.push_back(st);
    }
  }
  // his own recordings, one bank per take: see assets/audio/steps/CREDITS-ahmed-steps.txt
  loadSliceBank(g_dir + "steps/ahmed-walk.bin", g_stepsWalk);
  loadSliceBank(g_dir + "steps/ahmed-run.bin", g_stepsRun);
  loadSliceBank(g_dir + "steps/ahmed-crouch.bin", g_stepsCrouch);

}

void Audio::init(const char* assetDir){
  loadAssets(assetDir);
  if(getenv("MAZE_AUDIO_DEBUG")){
    const char* nm[SMP_COUNT] = { "footstep", "key", "growl", "win", "lose", "monster", "heartbeat",
                                   "breath", "door", "creak", "drip", "ambience", "zoom", "ring", "flash", "clatter" };
    for(int i = 0; i < SMP_COUNT; i++)
      fprintf(stderr, "[audio] %s: %s (%d frames @ %.0f Hz)\n", nm[i], g_smp[i].ok ? "loaded" : "synthesised",
              (int)g_smp[i].pcm.size(), g_smp[i].rate);
    fprintf(stderr, "[audio] step pack: %d recorded steps loaded\n", (int)g_steps.size());
    fprintf(stderr, "[audio] his steps: walk %d, run %d, crouch %d slices\n",
            (int)g_stepsWalk.size(), (int)g_stepsRun.size(), (int)g_stepsCrouch.size());
  }
  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  cfg.playback.format = ma_format_f32;
  cfg.playback.channels = 2;
  cfg.sampleRate = 48000;
  cfg.dataCallback = dataCallback;
  if(ma_device_init(NULL, &cfg, &g_dev) != MA_SUCCESS){ ok = false; return; }
  g_sr = (float)g_dev.sampleRate;
  if(ma_device_start(&g_dev) != MA_SUCCESS){ ma_device_uninit(&g_dev); ok = false; return; }
  ok = g_devOk = true;

  Voice* amb = allocVoice(CUE_AMBIENCE);
  amb->dur = 1000.0f; amb->vol = 0.55f;
  amb->loop = true;
  if(g_smp[SMP_AMBIENCE].ok){ amb->smp = &g_smp[SMP_AMBIENCE]; amb->vol = 0.42f; }

  Voice* gr = allocVoice(CUE_GROWL);
  gr->dur = 1000.0f; gr->vol = 0.55f;
  gr->loop = true;
  if(g_smp[SMP_MONSTER].ok){ gr->smp = &g_smp[SMP_MONSTER]; gr->rate = 0.55f; }
  else if(g_smp[SMP_GROWL].ok){ gr->smp = &g_smp[SMP_GROWL]; gr->rate = 0.62f; }
}

void Audio::shutdown(){
  if(g_devOk){ ma_device_uninit(&g_dev); g_devOk = false; ok = false; }
}

static void oneShot(int cue, int smpId, float dur, float vol, float rate = 1.0f){
  if(!g_devOk) return;
  Voice* v = allocVoice(cue);
  v->dur = dur; v->vol = vol;
  if(smpId >= 0 && g_smp[smpId].ok){ v->smp = &g_smp[smpId]; v->rate = rate; }
}

// one shot from a recorded sample, with a pitch and a lowpass, used for the step pack
static void oneShotStep(int cue, const Sample* smp, float vol, float rate, float lp){
  if(!g_devOk || !smp || smp->pcm.empty()) return;
  Voice* v = allocVoice(cue);
  v->smp = smp; v->pos = 0.0f; v->rate = rate; v->vol = vol; v->lpc = lp; v->dur = 2.0f;
}

void Audio::footstep(int mode, float speed){
  if(muted) return;
  float jitter = ((float)(rand() % 1000) / 1000.0f - 0.5f) * 0.03f;   // a little, not a chipmunk
  // his own footsteps first: one real step from the matching take, never the same one twice running,
  // and the playback rate follows how fast he is actually moving against the speed that mode is for
  {
    const float nominal[3] = { 3.3f, 5.6f, 1.7f };     // walk, run, crouch, m/s
    std::vector<Sample>* bank = (mode == 2) ? &g_stepsCrouch : (mode == 1 ? &g_stepsRun : &g_stepsWalk);
    int* last = (mode == 2) ? &g_lastCrouch : (mode == 1 ? &g_lastRun : &g_lastWalk);
    int idx = pickSlice(*bank, *last);
    if(idx >= 0){
      float sp = speed > 0.05f ? speed : nominal[mode < 0 ? 0 : (mode > 2 ? 2 : mode)];
      float rate = sp / nominal[mode < 0 ? 0 : (mode > 2 ? 2 : mode)];
      if(rate < 0.85f) rate = 0.85f;
      if(rate > 1.15f) rate = 1.15f;
      rate += jitter;
      const Sample& sm = (*bank)[(size_t)idx];
      if(mode == 2)      oneShotStep(CUE_STEP_CROUCH, &sm, 0.34f, rate, 0.30f);   // quietest and dullest
      else if(mode == 1) oneShotStep(CUE_STEP_RUN, &sm, 0.92f, rate, 1.0f);
      else               oneShotStep(CUE_STEP_WALK, &sm, 0.76f, rate, 1.0f);
      return;
    }
  }
  // no banks on disk: the CC0 stone pack
  if(!g_steps.empty()){
    const Sample& sm = g_steps[(size_t)(rand() % (int)g_steps.size())];
    if(mode == 2)      oneShotStep(CUE_STEP_CROUCH, &sm, 0.34f, 0.86f + jitter * 0.5f, 0.30f);
    else if(mode == 1) oneShotStep(CUE_STEP_RUN, &sm, 0.92f, 1.12f + jitter, 1.0f);
    else               oneShotStep(CUE_STEP_WALK, &sm, 0.76f, 1.00f + jitter, 1.0f);
    return;
  }
  // no pack on disk: fall back to the synth voice so the game is never silent
  if(mode == 2){
    oneShot(CUE_STEP_CROUCH, -1, 0.30f, 0.42f, 0.96f + jitter);
  } else if(mode == 1){
    oneShot(CUE_STEP_RUN, -1, 0.42f, 0.92f, 1.06f + jitter);
  } else {
    oneShot(CUE_STEP_WALK, -1, 0.36f, 0.80f, 1.0f + jitter);
  }
}

bool Audio::dumpFootsteps(const char* path){
  // offline render of three walk, three run and three crouch steps, at the gains and rates the game
  // actually uses, so the mix can be listened to and measured without a device
  const int SR = 22050;
  const float gap = 0.25f;
  std::vector<float> out;
  const char* nm[3] = { "walk", "run", "crouch" };
  const std::vector<Sample>* banks[3] = { &g_stepsWalk, &g_stepsRun, &g_stepsCrouch };
  float gains[3] = { 0.76f, 0.92f, 0.34f };
  float rates[3] = { 1.00f, 1.00f, 1.00f };
  for(int c = 0; c < 3; c++){
    const std::vector<Sample>& bank = *banks[c];
    fprintf(stderr, "[audio] %s: %d slices loaded from his recording\n", nm[c], (int)bank.size());
    for(int rep = 0; rep < 3; rep++){
      if(bank.empty()){ fprintf(stderr, "[audio] %s: EMPTY, nothing to render\n", nm[c]); break; }
      const Sample& st = bank[(size_t)(rep % (int)bank.size())];
      float pos = 0.0f, lpS = 0.0f;
      float peak = 0.0f;
      size_t n0 = out.size();
      for(size_t i = 0; i + 1 < st.pcm.size(); i++){
        size_t i0 = (size_t)pos;
        if(i0 + 1 >= st.pcm.size()) break;
        float frac = pos - (float)i0;
        float val = st.pcm[i0] * (1.0f - frac) + st.pcm[i0 + 1] * frac;
        pos += rates[c] * (st.rate / (float)SR);
        if(c == 2){ lpS += (val - lpS) * 0.30f; val = lpS; }
        val *= gains[c];
        if(std::fabs(val) > peak) peak = std::fabs(val);
        out.push_back(val);
      }
      fprintf(stderr, "[audio] %s step %d: slice %d of %d, %.0f Hz, %d frames, gain %.2f, peak %.3f\n",
              nm[c], rep + 1, rep % (int)bank.size(), (int)bank.size(), st.rate, (int)(out.size() - n0), gains[c], peak);
      for(int i = 0; i < (int)(gap * SR); i++) out.push_back(0.0f);
    }
  }
  FILE* f = fopen(path, "wb");
  if(!f) return false;
  unsigned dataBytes = (unsigned)(out.size() * 2);
  unsigned char h[44] = {0};
  memcpy(h, "RIFF", 4);
  unsigned riff = 36 + dataBytes; memcpy(h + 4, &riff, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  unsigned fmtsz = 16; memcpy(h + 16, &fmtsz, 4);
  unsigned short pcm = 1, ch = 1; memcpy(h + 20, &pcm, 2); memcpy(h + 22, &ch, 2);
  unsigned rate = SR; memcpy(h + 24, &rate, 4);
  unsigned byterate = SR * 2; memcpy(h + 28, &byterate, 4);
  unsigned short align = 2, bits = 16; memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4); memcpy(h + 40, &dataBytes, 4);
  fwrite(h, 1, 44, f);
  for(size_t i = 0; i < out.size(); i++){
    float v2 = out[i]; if(v2 > 1.0f) v2 = 1.0f; if(v2 < -1.0f) v2 = -1.0f;
    short s16 = (short)(v2 * 32000.0f);
    fwrite(&s16, 2, 1, f);
  }
  fclose(f);
  return true;
}
bool Audio::dumpRing(const char* path){
  const int SR = 22050;
  Voice v; v.cue = CUE_RING; v.t = 0.0f; v.dur = 1.6f; v.seed = 999u;
  std::vector<float> out;
  float dt = 1.0f / (float)SR;
  for(int i = 0; i < SR * 2; i++){ out.push_back(synth(v, dt)); v.t += dt; }
  float peak = 0.0f; double sumsq = 0.0;
  for(size_t i = 0; i < out.size(); i++){ peak = std::max(peak, std::fabs(out[i])); sumsq += (double)out[i] * out[i]; }
  fprintf(stderr, "[audio] ring cue: SYNTHESISED %d frames @ %d Hz, peak %.3f, rms %.3f\n",
          (int)out.size(), SR, peak, (float)std::sqrt(sumsq / (double)out.size()));
  FILE* f = fopen(path, "wb");
  if(!f) return false;
  unsigned dataBytes = (unsigned)(out.size() * 2);
  unsigned char h[44] = {0};
  memcpy(h, "RIFF", 4);
  unsigned riff = 36 + dataBytes; memcpy(h + 4, &riff, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  unsigned fmtsz = 16; memcpy(h + 16, &fmtsz, 4);
  unsigned short pcm = 1, ch = 1; memcpy(h + 20, &pcm, 2); memcpy(h + 22, &ch, 2);
  unsigned rate = SR; memcpy(h + 24, &rate, 4);
  unsigned byterate = SR * 2; memcpy(h + 28, &byterate, 4);
  unsigned short align = 2, bits = 16; memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4); memcpy(h + 40, &dataBytes, 4);
  fwrite(h, 1, 44, f);
  for(size_t i = 0; i < out.size(); i++){
    float x = out[i]; if(x > 1.0f) x = 1.0f; if(x < -1.0f) x = -1.0f;
    short s16 = (short)(x * 32000.0f);
    fwrite(&s16, 2, 1, f);
  }
  fclose(f);
  return true;
}
bool Audio::dumpCues(const char* path){
  // one hit of every non-step cue, straight from the loaded clips, with the source printed
  const int SR = 22050;
  const int ids[7] = { SMP_MONSTER, SMP_HEART, SMP_BREATH, SMP_DOOR, SMP_CREAK, SMP_DRIP, SMP_AMBIENCE };
  const char* nm[7] = { "monster", "heartbeat", "breath", "door", "creak", "drip", "ambience" };
  std::vector<float> out;
  for(int k = 0; k < 7; k++){
    const Sample& s = g_smp[ids[k]];
    fprintf(stderr, "[audio] cue %s: %s (%d frames @ %.0f Hz)\n", nm[k], s.ok ? "recorded file" : "SYNTHESISED",
            (int)s.pcm.size(), s.rate);
    if(!s.ok) continue;
    size_t limit = s.pcm.size();
    if(ids[k] == SMP_AMBIENCE) limit = (size_t)(2.0f * s.rate);
    for(size_t i = 0; i < limit; i++) out.push_back(s.pcm[i]);
    for(int i = 0; i < (int)(0.25f * SR); i++) out.push_back(0.0f);
  }
  FILE* f = fopen(path, "wb");
  if(!f) return false;
  unsigned dataBytes = (unsigned)(out.size() * 2);
  unsigned char h[44] = {0};
  memcpy(h, "RIFF", 4);
  unsigned riff = 36 + dataBytes; memcpy(h + 4, &riff, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  unsigned fmtsz = 16; memcpy(h + 16, &fmtsz, 4);
  unsigned short pcm = 1, ch = 1; memcpy(h + 20, &pcm, 2); memcpy(h + 22, &ch, 2);
  unsigned rate = SR; memcpy(h + 24, &rate, 4);
  unsigned byterate = SR * 2; memcpy(h + 28, &byterate, 4);
  unsigned short align = 2, bits = 16; memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4); memcpy(h + 40, &dataBytes, 4);
  fwrite(h, 1, 44, f);
  for(size_t i = 0; i < out.size(); i++){
    float v = out[i]; if(v > 1.0f) v = 1.0f; if(v < -1.0f) v = -1.0f;
    short s16 = (short)(v * 32000.0f);
    fwrite(&s16, 2, 1, f);
  }
  fclose(f);
  return true;
}
void Audio::zoom(){
  // the recorded lens motor when the file is there, and the synthesised servo only as a fallback
  if(!muted) oneShot(CUE_ZOOM, g_smp[SMP_ZOOM].ok ? (int)SMP_ZOOM : -1, 1.10f, 0.85f);
}
int Audio::g_ringCount = 0;
void Audio::ring(){
  g_ringCount++;
  // the egg timer: a real recorded bell when the clip is there, the synth bell otherwise
  if(!muted) oneShot(CUE_RING, g_smp[SMP_RING].ok ? (int)SMP_RING : -1, 1.60f, 1.00f);
}
void Audio::flashBurst(){ if(!muted) oneShot(CUE_FLASH, g_smp[SMP_FLASH].ok ? (int)SMP_FLASH : -1, 1.10f, 1.00f); }
void Audio::clatter(){ if(!muted) oneShot(CUE_CLATTER, g_smp[SMP_CLATTER].ok ? (int)SMP_CLATTER : -1, 1.40f, 0.95f); }
void Audio::key(){ if(!muted) oneShot(CUE_KEY, SMP_KEY, 1.2f, 0.9f); }
void Audio::door(){ if(!muted) oneShot(CUE_DOOR, SMP_DOOR, 2.2f, 1.0f); }
void Audio::win(){ if(!muted) oneShot(CUE_WIN, SMP_WIN, 2.5f, 0.9f); }
void Audio::lose(){ if(!muted) oneShot(CUE_LOSE, SMP_LOSE, 3.0f, 0.9f); }

// ---- the intro cutscene's audio
bool Audio::movieLoad(const char* wavPath){
  g_movie = Sample();
  if(!loadWav(wavPath, g_movie)){ g_movie.ok = false; return false; }
  g_movie.ok = true;
  fprintf(stderr, "[audio] cutscene audio: %s, %d frames @ %.0f Hz (%.3f s)\n",
          wavPath, (int)g_movie.pcm.size(), g_movie.rate, (double)g_movie.pcm.size() / (double)g_movie.rate);
  return true;
}
void Audio::moviePlay(){
  if(!g_movie.ok || muted || !g_devOk) return;   // no device: the picture runs on the wall clock
  g_movieVoice = Voice();
  g_movieVoice.active = true;
  g_movieVoice.smp = &g_movie;
  g_movieVoice.pos = 0.0f;
  g_movieVoice.vol = 1.0f;
  g_movieVoice.pan = 0.0f;
  g_moviePos.store(0.0f);
  g_movieOn.store(true);
}
void Audio::movieStop(){
  g_movieVoice.active = false;
  g_movieOn.store(false);
  g_moviePos.store(-1.0f);
}
float Audio::movieTime() const { return g_movieVoice.active ? g_moviePos.load() : -1.0f; }
float Audio::movieLength() const { return g_movie.ok ? (float)((double)g_movie.pcm.size() / (double)g_movie.rate) : 0.0f; }
bool Audio::movieReady() const { return g_movie.ok; }

// Headless check: run the movie voice through the same per-sample code the device callback uses,
// for a fixed number of output frames, and report where the playhead ended up and how loud it was.
void Audio::renderMovieTest(int frames, float sr, float* outRms, float* outPeak){
  double sumsq = 0.0; float peak = 0.0f;
  for(int i = 0; i < frames; i++){
    float l = 0.0f, r = 0.0f;
    movieSample(l, r, sr);
    float v = 0.5f * (l + r);
    sumsq += (double)v * v;
    if(std::fabs(v) > peak) peak = std::fabs(v);
  }
  if(outRms) *outRms = (float)std::sqrt(sumsq / (double)(frames > 0 ? frames : 1));
  if(outPeak) *outPeak = peak;
}

void Audio::setVolumes(int master, int sfx, int mon){
  g_master = (master < 0 ? 0 : (master > 100 ? 100 : master)) / 100.0f;
  g_sfx = (sfx < 0 ? 0 : (sfx > 100 ? 100 : sfx)) / 100.0f;
  g_mon = (mon < 0 ? 0 : (mon > 100 ? 100 : mon)) / 100.0f;
}

void Audio::test(){
  if(!g_devOk || muted) return;
  oneShot(CUE_KEY, SMP_KEY, 1.2f, 0.9f);
  Voice* g = allocVoice(CUE_GROWL);
  g->dur = 3.0f; g->vol = 0.7f;
  if(g_smp[SMP_MONSTER].ok){ g->smp = &g_smp[SMP_MONSTER]; g->rate = 0.55f; }
  else if(g_smp[SMP_GROWL].ok){ g->smp = &g_smp[SMP_GROWL]; g->rate = 0.62f; }
}

void Audio::creak(){ if(!muted) oneShot(CUE_CREAK, SMP_CREAK, 2.6f, 0.55f); }
void Audio::drip(){ if(!muted) oneShot(CUE_DRIP, SMP_DRIP, 1.2f, 0.45f); }
void Audio::breath(float rate){ if(!muted) oneShot(CUE_BREATH, SMP_BREATH, 1.7f, 0.7f, rate); }

void Audio::setTension(float t){
  tension = t;
  g_ambVol = muted ? 0.0f : t * 0.85f;
}

void Audio::update(float dt){
  if(!ok || muted) return;
  if(tension > 0.35f){
    heartT -= dt;
    if(heartT <= 0.0f){
      heartT = 1.15f - 0.55f * tension;
      oneShot(CUE_HEART, SMP_HEART, 1.0f, 0.5f + 0.5f * tension);
    }
  } else heartT = 0.0f;
}

// ---------------------------------------------------------------- hunter cues
// The hunter is heard before it is seen. Every cue is placed by distance and by bearing
// relative to the camera, so the player can tell which side of him it is on.
static inline float clampf2(float v, float a, float b){ return v < a ? a : (v > b ? b : v); }
float Audio::hunterStepGain(float dist, float occl) const {
  // loud enough that a hunter 20 m away is unmistakable, dulled but not hidden by a wall
  float atten = 1.0f / (1.0f + dist * 0.10f);          // 4 m .71, 12 m .45, 24 m .29
  float wall = (occl > 0.5f) ? 0.72f : 1.0f;
  float g = 1.60f * atten * wall;
  return g > 1.0f ? 1.0f : g;
}
float Audio::hunterStepCutoff(float dist, float occl) const {
  // one-pole coefficient: 1 is open, small is muffled. Distance dulls it, a wall dulls it more.
  float c = 1.0f - clampf2(dist / 30.0f, 0.0f, 1.0f) * 0.55f - (occl > 0.5f ? 0.25f : 0.0f);
  if(c < 0.10f) c = 0.10f;
  return c;
}

void Audio::hunterStep(float dist, float pan, float occl){
  if(!g_devOk || muted) return;
  float vol = hunterStepGain(dist, occl);
  float cut = hunterStepCutoff(dist, occl);
  Voice* v = allocVoice(CUE_STEP_RUN);
  v->dur = 0.55f;
  v->rate = 0.82f + ((float)(rand() % 1000) / 1000.0f - 0.5f) * 0.06f;   // heavier and slower than yours
  v->vol = vol; v->pan = pan; v->lpc = cut;
  if(!g_steps.empty()) v->smp = &g_steps[(size_t)(rand() % (int)g_steps.size())];
}

void Audio::hunterBreath(float dist, float pan, float occl){
  if(!g_devOk || muted) return;
  float vol = 3.6f / (1.0f + dist * 0.14f);            // 6 m 1.6, 14 m 1.2, 26 m .77
  if(occl > 0.5f) vol *= 0.72f;
  if(vol > 1.6f) vol = 1.6f;
  Voice* v = allocVoice(CUE_BREATH);
  v->dur = 2.0f; v->vol = vol; v->pan = pan;
  v->lpc = hunterStepCutoff(dist, occl);
  if(g_smp[SMP_BREATH].ok){ v->smp = &g_smp[SMP_BREATH]; v->rate = 0.60f; }
}

static void writeWavStereo(const char* path, const std::vector<float>& inter, int sr){
  FILE* f = fopen(path, "wb");
  if(!f) return;
  unsigned dataBytes = (unsigned)(inter.size() * 2);
  unsigned char h[44] = {0};
  memcpy(h, "RIFF", 4);
  unsigned riff = 36 + dataBytes; memcpy(h + 4, &riff, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  unsigned fmtsz = 16; memcpy(h + 16, &fmtsz, 4);
  unsigned short pcm = 1, ch = 2; memcpy(h + 20, &pcm, 2); memcpy(h + 22, &ch, 2);
  unsigned rate = (unsigned)sr; memcpy(h + 24, &rate, 4);
  unsigned byterate = (unsigned)sr * 4; memcpy(h + 28, &byterate, 4);
  unsigned short align = 4, bits = 16; memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4); memcpy(h + 40, &dataBytes, 4);
  fwrite(h, 1, 44, f);
  for(size_t i = 0; i < inter.size(); i++){
    float v = inter[i]; if(v > 1.0f) v = 1.0f; if(v < -1.0f) v = -1.0f;
    short s16 = (short)(v * 32000.0f);
    fwrite(&s16, 2, 1, f);
  }
  fclose(f);
}

bool Audio::dumpHunter(const char* path){
  // Offline render through the same synthesis and the same pan law as the live mixer:
  // the same step at five bearings, then breathing at three distances. Stereo, so the
  // left/right balance can be measured rather than claimed.
  const int SR = 22050;
  std::vector<float> out;
  const float pans[5] = { -1.0f, -0.5f, 0.0f, 0.5f, 1.0f };
  const float dists[5] = { 4.0f, 8.0f, 12.0f, 20.0f, 30.0f };
  for(int k = 0; k < 5; k++){
    // one step at 12 m, swung across the field
    float seg = 0.75f;
    int n = (int)(seg * SR);
    Voice v; v.cue = CUE_STEP_RUN; v.seed = 7717u + k * 331u; v.t = 0.0f;
    const Sample* sp = g_steps.empty() ? nullptr : &g_steps[(size_t)k % g_steps.size()];
    float pos = 0.0f;
    float vol = hunterStepGain(12.0f, 0.0f), cut = hunterStepCutoff(12.0f, 0.0f);
    float lpS = 0.0f;
    float pl = std::sqrt(1.0f - pans[k]), pr = std::sqrt(1.0f + pans[k]);
    for(int i = 0; i < n; i++){
      float val;
      if(sp && !sp->pcm.empty()){
        size_t i0 = (size_t)pos;
        if(i0 + 1 >= sp->pcm.size()){ pos = 0.0f; i0 = 0; }
        float frac = pos - (float)i0;
        val = sp->pcm[i0] * (1.0f - frac) + sp->pcm[i0 + 1] * frac;
        pos += 0.80f * (sp->rate / (float)SR);
      } else val = synth(v, 1.0f / SR);
      lpS += (val - lpS) * cut;
      float g = lpS * vol;
      out.push_back(g * pl); out.push_back(g * pr);
      v.t += 1.0f / SR;
    }
    for(int i = 0; i < (int)(0.35f * SR); i++){ out.push_back(0.0f); out.push_back(0.0f); }
  }
  for(int k = 0; k < 5; k++){
    // the same step at five distances, dead ahead, so the fall-off can be measured
    int n = (int)(0.75f * SR);
    Voice v; v.cue = CUE_STEP_RUN; v.seed = 991u + k * 77u; v.t = 0.0f;
    const Sample* sp = g_steps.empty() ? nullptr : &g_steps[(size_t)k % g_steps.size()];
    float pos = 0.0f;
    float vol = hunterStepGain(dists[k], 0.0f), cut = hunterStepCutoff(dists[k], 0.0f);
    float lpS = 0.0f;
    for(int i = 0; i < n; i++){
      float val;
      if(sp && !sp->pcm.empty()){
        size_t i0 = (size_t)pos;
        if(i0 + 1 >= sp->pcm.size()){ pos = 0.0f; i0 = 0; }
        float frac = pos - (float)i0;
        val = sp->pcm[i0] * (1.0f - frac) + sp->pcm[i0 + 1] * frac;
        pos += 0.80f * (sp->rate / (float)SR);
      } else val = synth(v, 1.0f / SR);
      lpS += (val - lpS) * cut;
      float g = lpS * vol;
      out.push_back(g); out.push_back(g);
      v.t += 1.0f / SR;
    }
    for(int i = 0; i < (int)(0.35f * SR); i++){ out.push_back(0.0f); out.push_back(0.0f); }
  }
  for(int k = 0; k < 3; k++){
    // breathing at 6, 14 and 26 m
    const float bd[3] = { 6.0f, 14.0f, 26.0f };
    int n = (int)(2.2f * SR);
    float vol = 1.0f / (1.0f + bd[k] * 0.19f), cut = hunterStepCutoff(bd[k], 0.0f);
    float lpS = 0.0f;
    for(int i = 0; i < n; i++){
      float val;
      if(g_smp[SMP_BREATH].ok){
        const std::vector<float>& pcm = g_smp[SMP_BREATH].pcm;
        float pos = (float)i * 0.60f * (g_smp[SMP_BREATH].rate / (float)SR);
        size_t i0 = (size_t)pos;
        if(i0 + 1 >= pcm.size()) break;
        float frac = pos - (float)i0;
        val = pcm[i0] * (1.0f - frac) + pcm[i0 + 1] * frac;
      } else {
        Voice v; v.cue = CUE_BREATH; v.seed = 55u + k; v.t = (float)i / SR;
        val = synth(v, 1.0f / SR);
      }
      lpS += (val - lpS) * cut;
      float g = lpS * vol;
      out.push_back(g); out.push_back(g);
    }
    for(int i = 0; i < (int)(0.3f * SR); i++){ out.push_back(0.0f); out.push_back(0.0f); }
  }
  writeWavStereo(path, out, SR);
  return true;
}
