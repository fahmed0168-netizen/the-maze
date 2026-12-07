// THE MAZE - settings, key bindings, best times and their on-disk persistence.
#pragma once
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>

enum Action {
  A_FWD = 0, A_BACK, A_LEFT, A_RIGHT, A_RUN, A_CROUCH, A_JUMP, A_INTERACT,
  A_FLASH, A_THROW, A_PEEK_L, A_PEEK_R, A_PAUSE, A_COUNT
};

static const char* ACTION_LABELS[A_COUNT] = {
  "MOVE FORWARD", "MOVE BACK", "STRAFE LEFT", "STRAFE RIGHT", "RUN", "CROUCH",
  "JUMP / HOLD BREATH", "INTERACT / HIDE", "FLASHLIGHT", "THROW CAN",
  "PEEK LEFT", "PEEK RIGHT", "PAUSE"
};

// GLFW key codes. Negative values are mouse buttons: -1 left, -2 right.
static const int ACTION_DEFAULT_KEYS[A_COUNT] = {
  87 /*W*/, 83 /*S*/, 65 /*A*/, 68 /*D*/, 340 /*LSHIFT*/, 341 /*LCTRL*/, 32 /*SPACE*/,
  -1 /*left click*/, 70 /*F*/, 71 /*G*/, 81 /*Q*/, 69 /*E*/, 256 /*ESC*/
};

static const int PRESET_COUNT = 4;
static const char* PRESET_NAMES[PRESET_COUNT] = { "LOW", "MEDIUM", "HIGH", "ULTRA" };

struct Settings {
  int preset = 1;
  int aa = 0;               // antialiasing on the scene target (off by default: GT 210)
  float scale = 0.75f;      // render scale 0.40 - 1.00
  float uiScale = 1.00f;    // GUI scale 0.75 - 1.50: HUD, menus and text
  float fov = 74.0f;        // degrees
  float brightness = 1.0f;  // 0.50 - 1.80
  float fogFar = 32.0f;     // view distance, metres
  int volume = 70, sfxVol = 85, monVol = 100;
  float sens = 100.0f;      // percent
  bool invertY = false, bob = true, crosshair = true, showFps = false, full = false;
  int keys[A_COUNT];
  float best[6];
  bool bestSet[6];

  Settings(){ defaults(); }

  void defaults(){
    preset = 1; aa = 0; scale = 0.75f; uiScale = 1.00f; fov = 74.0f; brightness = 1.0f; fogFar = 32.0f;
    volume = 70; sfxVol = 85; monVol = 100; sens = 100.0f;
    invertY = false; bob = true; crosshair = true; showFps = false; full = false;
    for(int i = 0; i < A_COUNT; i++) keys[i] = ACTION_DEFAULT_KEYS[i];
    for(int i = 0; i < 6; i++){ best[i] = 0.0f; bestSet[i] = false; }
  }

  void applyPreset(int p){
    preset = p < 0 ? 0 : (p >= PRESET_COUNT ? PRESET_COUNT - 1 : p);
    // render scale is the biggest speed lever, then view distance
    static const float ps[PRESET_COUNT] = { 0.55f, 0.75f, 1.00f, 1.00f };
    static const float pf[PRESET_COUNT] = { 18.0f, 32.0f, 44.0f, 60.0f };
    static const float pv[PRESET_COUNT] = { 68.0f, 74.0f, 78.0f, 82.0f };
    scale = ps[preset]; fogFar = pf[preset]; fov = pv[preset];
  }

  bool down(const bool* keysDown, const bool* mouseDown, int action) const {
    int c = keys[action];
    if(c < 0){ int b = -c - 1; return b < 3 ? mouseDown[b] : false; }
    return c < 512 ? keysDown[c] : false;
  }
  bool pressed(const bool* keysPressed, const bool* mousePressed, int action) const {
    int c = keys[action];
    if(c < 0){ int b = -c - 1; return b < 3 ? mousePressed[b] : false; }
    return c < 512 ? keysPressed[c] : false;
  }

  static const char* keyName(int code, char* buf, size_t n){
    if(code < 0){ snprintf(buf, n, "%s", code == -1 ? "LEFT CLICK" : (code == -2 ? "RIGHT CLICK" : "MOUSE")); return buf; }
    switch(code){
      case 32: return "SPACE";
      case 256: return "ESC";
      case 257: return "ENTER";
      case 258: return "TAB";
      case 259: return "BACKSPACE";
      case 262: return "RIGHT";
      case 263: return "LEFT";
      case 264: return "DOWN";
      case 265: return "UP";
      case 340: return "LEFT SHIFT";
      case 341: return "LEFT CTRL";
      case 342: return "LEFT ALT";
      case 344: return "RIGHT SHIFT";
      case 345: return "RIGHT CTRL";
      default: break;
    }
    if(code >= 65 && code <= 90){ snprintf(buf, n, "%c", (char)code); return buf; }
    if(code >= 48 && code <= 57){ snprintf(buf, n, "%c", (char)code); return buf; }
    if(code >= 290 && code <= 301){ snprintf(buf, n, "F%d", code - 289); return buf; }
    snprintf(buf, n, "KEY %d", code);
    return buf;
  }

  // ---------------------------------------------------------------- disk
  bool save(const std::string& path) const {
    FILE* f = fopen(path.c_str(), "wb");
    if(!f) return false;
    fprintf(f, "# THE MAZE settings\n");
    fprintf(f, "preset %d\naa %d\nscale %.3f\nui %.3f\nfov %.2f\nbrightness %.3f\nfogfar %.2f\n", preset, aa, scale, uiScale, fov, brightness, fogFar);
    fprintf(f, "volume %d\nsfxvol %d\nmonvol %d\nsens %.2f\n", volume, sfxVol, monVol, sens);
    fprintf(f, "inverty %d\nbob %d\ncrosshair %d\nshowfps %d\nfull %d\n", (int)invertY, (int)bob, (int)crosshair, (int)showFps, (int)full);
    for(int i = 0; i < A_COUNT; i++) fprintf(f, "key%d %d\n", i, keys[i]);
    for(int i = 0; i < 6; i++) if(bestSet[i]) fprintf(f, "best%d %.2f\n", i, best[i]);
    fclose(f);
    return true;
  }

  bool load(const std::string& path){
    FILE* f = fopen(path.c_str(), "rb");
    if(!f) return false;
    char line[256];
    while(fgets(line, sizeof line, f)){
      char k[32] = {0}; double v = 0;
      if(sscanf(line, "%31s %lf", k, &v) != 2) continue;
      if(!strcmp(k, "preset")) preset = (int)v;
      else if(!strcmp(k, "aa")) aa = (int)v;
      else if(!strcmp(k, "scale")) scale = (float)v;
      else if(!strcmp(k, "ui")) uiScale = (float)v;
      else if(!strcmp(k, "fov")) fov = (float)v;
      else if(!strcmp(k, "brightness")) brightness = (float)v;
      else if(!strcmp(k, "fogfar")) fogFar = (float)v;
      else if(!strcmp(k, "volume")) volume = (int)v;
      else if(!strcmp(k, "sfxvol")) sfxVol = (int)v;
      else if(!strcmp(k, "monvol")) monVol = (int)v;
      else if(!strcmp(k, "sens")) sens = (float)v;
      else if(!strcmp(k, "inverty")) invertY = v != 0;
      else if(!strcmp(k, "bob")) bob = v != 0;
      else if(!strcmp(k, "crosshair")) crosshair = v != 0;
      else if(!strcmp(k, "showfps")) showFps = v != 0;
      else if(!strcmp(k, "full")) full = v != 0;
      else if(!strncmp(k, "key", 3)){ int i = atoi(k + 3); if(i >= 0 && i < A_COUNT) keys[i] = (int)v; }
      else if(!strncmp(k, "best", 4)){ int i = atoi(k + 4); if(i >= 0 && i < 6){ best[i] = (float)v; bestSet[i] = true; } }
    }
    fclose(f);
    clampAll();
    return true;
  }

  void clampAll(){
    aa = aa ? 1 : 0;
    if(preset < 0) preset = 0;
    if(preset >= PRESET_COUNT) preset = PRESET_COUNT - 1;
    scale = scale < 0.40f ? 0.40f : (scale > 1.0f ? 1.0f : scale);
    uiScale = uiScale < 0.75f ? 0.75f : (uiScale > 1.50f ? 1.50f : uiScale);
    fov = fov < 60.0f ? 60.0f : (fov > 100.0f ? 100.0f : fov);
    brightness = brightness < 0.50f ? 0.50f : (brightness > 1.80f ? 1.80f : brightness);
    fogFar = fogFar < 16.0f ? 16.0f : (fogFar > 60.0f ? 60.0f : fogFar);
    if(volume < 0) volume = 0; if(volume > 100) volume = 100;
    if(sfxVol < 0) sfxVol = 0; if(sfxVol > 100) sfxVol = 100;
    if(monVol < 0) monVol = 0; if(monVol > 100) monVol = 100;
    sens = sens < 20.0f ? 20.0f : (sens > 200.0f ? 200.0f : sens);
    for(int i = 0; i < A_COUNT; i++){
      if(keys[i] < -3) keys[i] = ACTION_DEFAULT_KEYS[i];
      if(keys[i] > 511) keys[i] = ACTION_DEFAULT_KEYS[i];
    }
  }

  // rebinding: swap with whoever already holds the key
  void bind(int action, int code){
    for(int i = 0; i < A_COUNT; i++) if(i != action && keys[i] == code) keys[i] = keys[action];
    keys[action] = code;
  }

  bool recordTime(int diffIdx, float t){
    if(diffIdx < 0 || diffIdx >= 6) return false;
    if(!bestSet[diffIdx] || t < best[diffIdx]){ best[diffIdx] = t; bestSet[diffIdx] = true; return true; }
    return false;
  }
};
