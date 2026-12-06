// THE MAZE - audio.cpp
// All cues are synthesised into a small mixer, so the shipped exe has no audio dependencies.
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

enum Cue { CUE_FOOT = 0, CUE_KEY, CUE_DOOR, CUE_WIN, CUE_LOSE, CUE_HEART, CUE_GROWL, CUE_AMBIENCE, CUE_COUNT };

struct Voice {
  bool active = false;
  int cue = 0;
  float t = 0, dur = 0, vol = 1;
  unsigned int seed = 1;
  float lp = 0, lp2 = 0;
};

static const int MAXV = 24;
static Voice g_v[MAXV];
static ma_device g_dev;
static bool g_devOk = false;
static float g_sr = 48000.0f;
static float g_ambVol = 0.0f;

static inline float frand(unsigned int& s){
  s = s * 1664525u + 1013904223u;
  return (float)((s >> 8) & 0xffffff) / 8388608.0f - 1.0f;
}

static Voice* allocVoice(int cue){
  for(int i = 0; i < MAXV; i++) if(!g_v[i].active){ g_v[i] = Voice(); g_v[i].active = true; g_v[i].cue = cue; g_v[i].seed = 12345u + i * 7919u; return &g_v[i]; }
  // steal the oldest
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
      if(vo.cue == CUE_GROWL) g *= g_ambVol;
      if(vo.cue == CUE_AMBIENCE) g *= 0.9f;
      s += synth(vo, dt) * g;
      vo.t += dt;
      if(vo.cue == CUE_GROWL || vo.cue == CUE_AMBIENCE){ if(vo.t > vo.dur) vo.t = 0.0f; }
      else if(vo.t > vo.dur){ vo.active = false; }
    }
    s = s / (1.0f + std::fabs(s) * 0.4f);      // soft clip
    o[i * 2 + 0] = s;
    o[i * 2 + 1] = s;
  }
}

void Audio::init(const char* assetDir){
  (void)assetDir;
  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  cfg.playback.format = ma_format_f32;
  cfg.playback.channels = 2;
  cfg.sampleRate = 48000;
  cfg.dataCallback = dataCallback;
  if(ma_device_init(NULL, &cfg, &g_dev) != MA_SUCCESS){ ok = false; return; }
  g_sr = (float)g_dev.sampleRate;
  if(ma_device_start(&g_dev) != MA_SUCCESS){ ma_device_uninit(&g_dev); ok = false; return; }
  ok = g_devOk = true;
  // continuous beds
  Voice* amb = allocVoice(CUE_AMBIENCE);
  amb->dur = 1000.0f; amb->vol = 0.55f;
  Voice* gr = allocVoice(CUE_GROWL);
  gr->dur = 1000.0f; gr->vol = 0.9f;
}

void Audio::shutdown(){
  if(g_devOk){ ma_device_uninit(&g_dev); g_devOk = false; ok = false; }
}

static void oneShot(int cue, float dur, float vol){
  if(!g_devOk) return;
  Voice* v = allocVoice(cue);
  v->dur = dur; v->vol = vol;
}

void Audio::footstep(){ if(!muted) oneShot(CUE_FOOT, 0.18f, 0.55f); }
void Audio::key(){ if(!muted) oneShot(CUE_KEY, 1.2f, 1.0f); }
void Audio::door(){ if(!muted) oneShot(CUE_DOOR, 2.2f, 1.0f); }
void Audio::win(){ if(!muted) oneShot(CUE_WIN, 1.4f, 1.0f); }
void Audio::lose(){ if(!muted) oneShot(CUE_LOSE, 1.8f, 1.0f); }

void Audio::setTension(float t){
  tension = t;
  g_ambVol = muted ? 0.0f : t * 0.55f;
}

void Audio::update(float dt){
  if(!ok || muted){ return; }
  if(tension > 0.35f){
    heartT -= dt;
    if(heartT <= 0.0f){
      heartT = 1.15f - 0.55f * tension;
      oneShot(CUE_HEART, 0.5f, 0.5f + 0.5f * tension);
    }
  } else heartT = 0.0f;
}
