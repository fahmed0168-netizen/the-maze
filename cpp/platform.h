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
  bool packToggle = false;   // mobile only: the INV button was tapped this frame
  void newFrame(){ for(int i=0;i<512;i++) pressed[i]=false; for(int i=0;i<3;i++) mousePressed[i]=false; dx=dy=0; wheel=0; }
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
  virtual unsigned targetFbo() { return 0; }
  virtual bool headless() { return false; }
  virtual const char* assetRoot() { return ""; }   // directory of the executable, with a trailing slash
  int width = 1280, height = 720;
  double dt = 0.016;
  Input in;
};

Platform* createPlatform(int argc, char** argv);
