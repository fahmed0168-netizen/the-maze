#pragma once
#include <cstdint>
#include <string>

struct Input {
  bool down[512] = {};
  bool pressed[512] = {};
  bool mouse[3] = {};
  bool mousePressed[3] = {};
  double mx = 0, my = 0, dx = 0, dy = 0;
  int wheel = 0;
  std::string textIn;        // characters typed this frame, UTF-8, cleared every newFrame
  bool packToggle = false;   // mobile only: the INV button was tapped this frame
  // mobile only: the key (or negative mouse button) each game action is bound to, filled by the game
  // from its own settings every frame so an on-screen button always writes the key the game reads
  int keyForAction[24] = {};
  // touch controls write these two directly, one slot per action, so a finger on a control is the
  // only thing that can raise an action on a touch screen. actDown is held state, actPressed is the
  // edge, cleared with the rest of the edges at the top of the frame.
  bool actDown[32] = {};
  bool actPressed[32] = {};
  void newFrame(){ for(int i=0;i<512;i++) pressed[i]=false; for(int i=0;i<3;i++) mousePressed[i]=false;
                   for(int i=0;i<32;i++) actPressed[i]=false; dx=dy=0; wheel=0; textIn.clear(); }
};

// a child process whose stdout the game reads a line at a time: the tunnel is started and watched
// from inside the game, so nothing may open a console window
struct ChildProc {
  virtual ~ChildProc() {}
  virtual bool running() = 0;                 // still alive
  virtual int readLine(char* out, int cap) = 0;   // 1 = a line, 0 = nothing yet, -1 = end of output
  virtual void kill() = 0;
};

struct Platform {
  virtual ~Platform() {}
  virtual bool init(int w, int h, const char* title) = 0;
  virtual void beginFrame() = 0;   // polls events, sets dt, updates Input
  virtual void endFrame() = 0;     // presents the frame
  virtual bool alive() = 0;
  virtual void screenshot(const char* path) = 0;
  virtual void setCursorVisible(bool v) { (void)v; }
  virtual void setFullscreen(bool on) { (void)on; }
  // change the window's pixel size (used by the fullscreen resolution setting)
  virtual void setResolution(int w, int h) { (void)w; (void)h; }
  virtual bool fullscreen() { return false; }
  virtual void requestClose() {}
  virtual void* glProc(const char* name) = 0;
  // start a child with its stdout and stderr captured, no console window; nullptr if it could not start
  virtual ChildProc* spawnCapture(const char* exe, const char* args) { (void)exe; (void)args; return nullptr; }
  virtual bool clipboardText(char* out, int cap) { (void)out; (void)cap; return false; }
  // the on-screen stick and buttons are for play only: a menu screen must not feed them
  virtual void setTouchControls(bool on) { (void)on; }
  virtual void setClipboardText(const char* s) { (void)s; }
  virtual unsigned targetFbo() { return 0; }
  virtual bool headless() { return false; }
  virtual const char* assetRoot() { return ""; }   // directory of the executable, with a trailing slash
  int width = 1280, height = 720;
  double dt = 0.016;
  Input in;
};

Platform* createPlatform(int argc, char** argv);

// one log line from the game into the platform log: the Android log file, stderr everywhere else
void mazeGameLog(const char* fmt, ...);
