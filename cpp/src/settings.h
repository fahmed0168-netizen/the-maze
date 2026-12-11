// THE MAZE - settings, key bindings, best times and their on-disk persistence.
#pragma once
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#ifdef MAZE_GLES2
#include "mobileui.h"      // the on-screen control table the layout editor edits
#endif

enum Action {
  A_FWD = 0, A_BACK, A_LEFT, A_RIGHT, A_RUN, A_CROUCH, A_JUMP, A_INTERACT,
  A_FLASH, A_THROW, A_PEEK_L, A_PEEK_R, A_PAUSE,
  A_ZOOM, A_DEVICE, A_SLOT1, A_SLOT2, A_SLOT3, A_SLOT4, A_COUNT
};

static const char* ACTION_LABELS[A_COUNT] = {
  "MOVE FORWARD", "MOVE BACK", "STRAFE LEFT", "STRAFE RIGHT", "RUN", "CROUCH",
  "JUMP / HOLD BREATH", "INTERACT / HIDE", "FLASHLIGHT", "USE ITEM / THROW",
  "PEEK LEFT", "PEEK RIGHT", "PAUSE", "ZOOM", "HANDHELD DEVICE",
  "SLOT 1", "SLOT 2", "SLOT 3", "SLOT 4"
};

// GLFW key codes. Negative values are mouse buttons: -1 left, -2 right.
static const int ACTION_DEFAULT_KEYS[A_COUNT] = {
  87 /*W*/, 83 /*S*/, 65 /*A*/, 68 /*D*/, 340 /*LSHIFT*/, 341 /*LCTRL*/, 32 /*SPACE*/,
  -1 /*left click*/, 70 /*F*/, -2 /*right click*/, 81 /*Q*/, 69 /*E*/, 256 /*ESC*/,
  67 /*C*/, 258 /*TAB*/, 49 /*1*/, 50 /*2*/, 51 /*3*/, 52 /*4*/
};

// fullscreen resolutions, the list he sent
struct ResMode { const char* label; int w, h; };
static const int RES_COUNT = 6;
static const ResMode RES_MODES[RES_COUNT] = {
  { "2K FHD",   2560, 1440 },
  { "1080p FHD", 1920, 1080 },
  { "720p HD",  1280, 720 },
  { "480p SD",   854, 480 },
  { "360p SD",   640, 360 },
  { "240p SD",   426, 240 },
};

static const int PRESET_COUNT = 5;
static const char* PRESET_NAMES[PRESET_COUNT] = { "LOW", "MEDIUM", "HIGH", "ULTRA", "DEFAULT" };

struct Settings {
  int preset = PRESET_COUNT - 1;   // DEFAULT, out of the box
  int aa = 1;               // antialiasing on the scene target (on by default now)
  bool uiAuto = true;       // GUI scale follows the window height
  int resIdx = 1;           // fullscreen resolution index into RES_MODES
  float scale = 0.75f;      // render scale 0.40 - 1.00
  float uiScale = 1.00f;    // GUI scale 0.75 - 1.50: HUD, menus and text
  float fov = 74.0f;        // degrees
  float brightness = 1.0f;  // 0.50 - 1.80
  float fogFar = 32.0f;     // view distance, metres
  float devScale = 1.00f;   // handheld size 0.70 - 1.60, 1.00 is the size it has always been
  float battScale = 1.00f;  // the camera's charge meter, 0.60 - 2.00, anchored in the corner
  bool setupDone = false;   // the first-run setup has been confirmed or skipped
  int volume = 70, sfxVol = 85, monVol = 100;
  float sens = 100.0f;      // percent
  bool invertY = false, bob = true, crosshair = true, showFps = false, full = true;
  // screen effects, applied after the 3D pass: 0 vignette, 1 chromatic aberration, 2 film grain,
  // 3 low fog, 4 cold grade, 5 VHS glitch, 6 bloom, 7 screen curvature
  static const int FX_COUNT = 8;
  int fxOn[FX_COUNT];
  float fxAmt[FX_COUNT];
  int keys[A_COUNT];
#ifdef MAZE_GLES2
  // where every on-screen control sits and how big it is: slot 0 is the stick, then the buttons
  float tlX[mobileui::slotCount], tlY[mobileui::slotCount], tlR[mobileui::slotCount];
#endif
  float best[6];
  bool bestSet[6];

  Settings(){ defaults(); }

  void defaults(){
    // DEFAULT is what the game ships with now: render scale 40%, view distance 60 m,
    // brightness 50%, and everything else as it ships.
    preset = PRESET_COUNT - 1; scale = 0.40f; fogFar = 60.0f; brightness = 0.50f;
    aa = 1; uiAuto = true; resIdx = 1; uiScale = 1.00f; fov = 70.0f; devScale = 1.00f; battScale = 1.00f;
    volume = 70; sfxVol = 85; monVol = 100; sens = 100.0f;
    invertY = false; bob = true; crosshair = true; showFps = false; full = true;
    for(int i = 0; i < A_COUNT; i++) keys[i] = ACTION_DEFAULT_KEYS[i];
#ifdef MAZE_GLES2
    mobileui::Layout dl = mobileui::defaultLayout();
    for(int i = 0; i < mobileui::slotCount; i++){ tlX[i] = dl.x[i]; tlY[i] = dl.y[i]; tlR[i] = dl.r[i]; }
#endif
    for(int i = 0; i < 6; i++){ best[i] = 0.0f; bestSet[i] = false; }
    // defaults tuned for a GT 210: the cheap ones on, the two that cost a pass or fight the
    // darkness off. Everything is switchable in SETTINGS > EFFECTS.
    // he asked for everything on and at full strength out of the box, and his card holds 60 fps
    // at LOW with all of it, so that is the default now. Every one is still switchable.
    for(int i = 0; i < FX_COUNT; i++){ fxOn[i] = 1; fxAmt[i] = 1.00f; }
  }

  bool anyFx() const {
    for(int i = 0; i < FX_COUNT; i++) if(fxOn[i] && fxAmt[i] > 0.001f) return true;
    return false;
  }

  void applyPreset(int p){
    preset = p < 0 ? 0 : (p >= PRESET_COUNT ? PRESET_COUNT - 1 : p);
    // render scale is the biggest speed lever, then view distance
    static const float ps[PRESET_COUNT] = { 0.55f, 0.75f, 1.00f, 1.00f, 0.40f };
    static const float pf[PRESET_COUNT] = { 18.0f, 32.0f, 44.0f, 60.0f, 60.0f };
    // the field of view is his, not the preset's: a preset must not move it
    if(preset == PRESET_COUNT - 1){
      // DEFAULT is the one that puts everything back to how it ships, then sets the three
      // numbers he asked for: render scale 40%, view distance 60 m, brightness 50%
      defaults();
      preset = PRESET_COUNT - 1;
      scale = 0.40f; fogFar = 60.0f; brightness = 0.50f;
      return;
    }
    scale = ps[preset]; fogFar = pf[preset];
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
    fprintf(f, "# MAZEBOUND settings\n");
    fprintf(f, "preset %d\naa %d\nscale %.3f\nui %.3f\nfov %.2f\nbrightness %.3f\nfogfar %.2f\ndevsize %.3f\nbattscale %.3f\n", preset, aa, scale, uiScale, fov, brightness, fogFar, devScale, battScale);
    fprintf(f, "volume %d\nsfxvol %d\nmonvol %d\nsens %.2f\n", volume, sfxVol, monVol, sens);
    fprintf(f, "inverty %d\nbob %d\ncrosshair %d\nshowfps %d\nfull %d\n", (int)invertY, (int)bob, (int)crosshair, (int)showFps, (int)full);
    fprintf(f, "uiauto %d\nresidx %d\nsetup %d\n", (int)uiAuto, resIdx, (int)setupDone);
    for(int i = 0; i < A_COUNT; i++) fprintf(f, "key%d %d\n", i, keys[i]);
    for(int i = 0; i < 6; i++) if(bestSet[i]) fprintf(f, "best%d %.2f\n", i, best[i]);
    for(int i = 0; i < FX_COUNT; i++) fprintf(f, "fx%d %d %.3f\n", i, fxOn[i], fxAmt[i]);
#ifdef MAZE_GLES2
    for(int i = 0; i < mobileui::slotCount; i++) fprintf(f, "tl%d %.4f %.4f %.4f\n", i, tlX[i], tlY[i], tlR[i]);
#endif
    fclose(f);
    return true;
  }

  bool load(const std::string& path){
    FILE* f = fopen(path.c_str(), "rb");
    if(!f) return false;
    char line[256];
    bool sawSetup = false;
    while(fgets(line, sizeof line, f)){
      char k[32] = {0}; double v = 0, v2 = 0, v3 = 0;
      int got = sscanf(line, "%31s %lf %lf %lf", k, &v, &v2, &v3);
      if(got < 2) continue;
      if(!strcmp(k, "preset")) preset = (int)v;
      else if(!strcmp(k, "aa")) aa = (int)v;
      else if(!strcmp(k, "scale")) scale = (float)v;
      else if(!strcmp(k, "ui")) uiScale = (float)v;
      else if(!strcmp(k, "fov")) fov = (float)v;
      else if(!strcmp(k, "brightness")) brightness = (float)v;
      else if(!strcmp(k, "fogfar")) fogFar = (float)v;
      else if(!strcmp(k, "devsize")) devScale = (float)v;
      else if(!strcmp(k, "battscale")) battScale = (float)v;
      else if(!strcmp(k, "setup")){ setupDone = v != 0; sawSetup = true; }
      else if(!strcmp(k, "volume")) volume = (int)v;
      else if(!strcmp(k, "sfxvol")) sfxVol = (int)v;
      else if(!strcmp(k, "monvol")) monVol = (int)v;
      else if(!strcmp(k, "sens")) sens = (float)v;
      else if(!strcmp(k, "inverty")) invertY = v != 0;
      else if(!strcmp(k, "bob")) bob = v != 0;
      else if(!strcmp(k, "crosshair")) crosshair = v != 0;
      else if(!strcmp(k, "showfps")) showFps = v != 0;
      else if(!strcmp(k, "full")) full = v != 0;
      else if(!strcmp(k, "uiauto")) uiAuto = v != 0;
      else if(!strcmp(k, "residx")) resIdx = (int)v;
      else if(!strncmp(k, "key", 3)){ int i = atoi(k + 3); if(i >= 0 && i < A_COUNT) keys[i] = (int)v; }
      else if(!strncmp(k, "best", 4)){ int i = atoi(k + 4); if(i >= 0 && i < 6){ best[i] = (float)v; bestSet[i] = true; } }
      else if(!strncmp(k, "fx", 2)){ int i = atoi(k + 2); if(i >= 0 && i < FX_COUNT){ fxOn[i] = v != 0 ? 1 : 0; if(got >= 3) fxAmt[i] = (float)v2; } }
#ifdef MAZE_GLES2
      else if(!strncmp(k, "tl", 2)){ int i = atoi(k + 2); if(i >= 0 && i < mobileui::slotCount && got >= 4){ tlX[i] = (float)v; tlY[i] = (float)v2; tlR[i] = (float)v3; } }
#endif
    }
    fclose(f);
    if(!sawSetup) setupDone = true;   // a settings.cfg from before the setup screen: skip it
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
    devScale = devScale < 0.70f ? 0.70f : (devScale > 1.60f ? 1.60f : devScale);
    battScale = battScale < 0.60f ? 0.60f : (battScale > 2.00f ? 2.00f : battScale);
    if(volume < 0) volume = 0; if(volume > 100) volume = 100;
    if(sfxVol < 0) sfxVol = 0; if(sfxVol > 100) sfxVol = 100;
    if(monVol < 0) monVol = 0; if(monVol > 100) monVol = 100;
    sens = sens < 20.0f ? 20.0f : (sens > 200.0f ? 200.0f : sens);
    if(resIdx < 0) resIdx = 0;
    if(resIdx >= 6) resIdx = 5;
    for(int i = 0; i < A_COUNT; i++){
      if(keys[i] < -3) keys[i] = ACTION_DEFAULT_KEYS[i];
      if(keys[i] > 511) keys[i] = ACTION_DEFAULT_KEYS[i];
    }
    for(int i = 0; i < FX_COUNT; i++){
      fxOn[i] = fxOn[i] ? 1 : 0;
      if(fxAmt[i] < 0.0f) fxAmt[i] = 0.0f;
      if(fxAmt[i] > 1.0f) fxAmt[i] = 1.0f;
    }
#ifdef MAZE_GLES2
    for(int i = 0; i < mobileui::slotCount; i++){
      if(tlX[i] < mobileui::keepX0) tlX[i] = mobileui::keepX0;
      if(tlX[i] > mobileui::keepX1) tlX[i] = mobileui::keepX1;
      if(tlY[i] < mobileui::keepY0) tlY[i] = mobileui::keepY0;
      if(tlY[i] > mobileui::keepY1) tlY[i] = mobileui::keepY1;
      if(!(tlR[i] >= mobileui::minRFor(i))) tlR[i] = mobileui::minRFor(i);
      if(tlR[i] > mobileui::maxRFor(i)) tlR[i] = mobileui::maxRFor(i);
    }
#endif
  }

#ifdef MAZE_GLES2
  // the settings copy into the table the game draws from and the platform hit-tests
  void toLive() const {
    mobileui::Layout& L = mobileui::live();
    for(int i = 0; i < mobileui::slotCount; i++){ L.x[i] = tlX[i]; L.y[i] = tlY[i]; L.r[i] = tlR[i]; }
    mobileui::sanitise(L);
  }
  void fromLive(){
    const mobileui::Layout& L = mobileui::live();
    for(int i = 0; i < mobileui::slotCount; i++){ tlX[i] = L.x[i]; tlY[i] = L.y[i]; tlR[i] = L.r[i]; }
  }
#endif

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
