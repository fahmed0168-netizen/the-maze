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

enum Cue { CUE_FOOT = 0, CUE_KEY, CUE_DOOR, CUE_WIN, CUE_LOSE, CUE_HEART, CUE_GROWL, CUE_AMBIENCE, CUE_COUNT };
enum { SMP_FOOT = 0, SMP_KEY, SMP_GROWL, SMP_WIN, SMP_LOSE, SMP_COUNT };

struct Sample {
  std::vector<float> pcm;
  float rate = 44100.0f;
  bool ok = false;
};

static Sample g_smp[SMP_COUNT];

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
};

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

static void dataCallback(ma_device* dev, void* out, const void* in, ma_uint32 frames){
  (void)dev; (void)in;
  float* o = (float*)out;
  float dt = 1.0f / g_sr;
  for(ma_uint32 i = 0; i < frames; i++){
    float s = 0.0f;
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
      s += val * g;
      vo.t += dt;
      if(vo.loop){ if(vo.t > 1000.0f) vo.t = 0.0f; }
      else if(!vo.smp && vo.t > vo.dur){ vo.active = false; }
    }
    s = s / (1.0f + std::fabs(s) * 0.4f);      // soft clip
    o[i * 2 + 0] = s;
    o[i * 2 + 1] = s;
  }
}

void Audio::init(const char* assetDir){
  g_dir = assetDir ? assetDir : "";
  if(!g_dir.empty() && g_dir.back() != '/' && g_dir.back() != '\\') g_dir += "/";
  loadWav(g_dir + "sfx-footstep.wav", g_smp[SMP_FOOT]);
  loadWav(g_dir + "sfx-collect_wpn.wav", g_smp[SMP_KEY]);
  loadWav(g_dir + "sfx-enemyhit.wav", g_smp[SMP_GROWL]);
  loadWav(g_dir + "sfx-1up.wav", g_smp[SMP_WIN]);
  loadWav(g_dir + "sfx-death_jingle.wav", g_smp[SMP_LOSE]);

  if(getenv("MAZE_AUDIO_DEBUG")){
    const char* nm[SMP_COUNT] = { "footstep", "key", "growl", "win", "lose" };
    for(int i = 0; i < SMP_COUNT; i++)
      fprintf(stderr, "[audio] %s: %s (%d frames @ %.0f Hz)\n", nm[i], g_smp[i].ok ? "loaded" : "synthesised",
              (int)g_smp[i].pcm.size(), g_smp[i].rate);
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

  Voice* gr = allocVoice(CUE_GROWL);
  gr->dur = 1000.0f; gr->vol = 0.55f;
  gr->loop = true;
  if(g_smp[SMP_GROWL].ok){ gr->smp = &g_smp[SMP_GROWL]; gr->rate = 0.62f; }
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

void Audio::footstep(){ if(!muted) oneShot(CUE_FOOT, SMP_FOOT, 0.5f, 0.85f, 0.96f + 0.08f * (float)((int)(tension * 7) % 3)); }
void Audio::key(){ if(!muted) oneShot(CUE_KEY, SMP_KEY, 1.2f, 0.9f); }
void Audio::door(){ if(!muted) oneShot(CUE_DOOR, -1, 2.2f, 1.0f); }
void Audio::win(){ if(!muted) oneShot(CUE_WIN, SMP_WIN, 2.5f, 0.9f); }
void Audio::lose(){ if(!muted) oneShot(CUE_LOSE, SMP_LOSE, 3.0f, 0.9f); }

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
  if(g_smp[SMP_GROWL].ok){ g->smp = &g_smp[SMP_GROWL]; g->rate = 0.62f; }
}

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
      oneShot(CUE_HEART, -1, 0.5f, 0.5f + 0.5f * tension);
    }
  } else heartT = 0.0f;
}
