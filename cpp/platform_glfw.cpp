#if defined(_WIN32)
#include "platform.h"
#include <windows.h>
#define GLFW_INCLUDE_NONE
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <cstdio>
#include <cstring>
#include <vector>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

static Input* g_in = nullptr;
static GLFWwindow* g_win = nullptr;
static std::string g_shot;

static void keyCb(GLFWwindow*, int key, int, int action, int){
  if(!g_in || key < 0 || key >= 512) return;
  if(action == GLFW_PRESS){ g_in->down[key] = true; g_in->pressed[key] = true; }
  else if(action == GLFW_RELEASE){ g_in->down[key] = false; }
}
static void mouseBtnCb(GLFWwindow*, int b, int action, int){
  if(!g_in || b < 0 || b > 2) return;
  if(action == GLFW_PRESS){ g_in->mouse[b] = true; g_in->mousePressed[b] = true; }
  else if(action == GLFW_RELEASE){ g_in->mouse[b] = false; }
}
static double g_rawX = 0, g_rawY = 0;   // window coords; in.mx/in.my are framebuffer pixels
static void cursorCb(GLFWwindow*, double x, double y){
  if(!g_in) return;
  g_in->dx += x - g_rawX; g_in->dy += y - g_rawY;
  g_rawX = x; g_rawY = y;
}
static void scrollCb(GLFWwindow*, double, double dy){ if(g_in) g_in->wheel += (int)dy; }

struct GlfwPlatform : Platform {
  std::string root;
  const char* assetRoot() override { return root.c_str(); }
  double last = 0;
  bool init(int w, int h, const char* title) override {
    { char buf[MAX_PATH]; DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH); if(n){ std::string f(buf, n); size_t sl = f.find_last_of("\\/"); root = (sl == std::string::npos) ? std::string() : f.substr(0, sl + 1); } }
    // the tunnel check is an automated client: it must never put a second game window on the screen
    { const char* cl = GetCommandLineA(); if(cl && std::strstr(cl, "--net-selftest")){ glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); fprintf(stderr, "window: hidden (this is the tunnel check, not the game)\n"); } }
    width = w; height = h;
    if(!glfwInit()){ fprintf(stderr, "glfwInit failed\n"); return false; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    g_win = glfwCreateWindow(w, h, title, nullptr, nullptr);
    if(!g_win){ fprintf(stderr, "window creation failed\n"); return false; }
    glfwMakeContextCurrent(g_win);
    glfwSwapInterval(1);
    glfwSetKeyCallback(g_win, keyCb);
    glfwSetMouseButtonCallback(g_win, mouseBtnCb);
    glfwSetCursorPosCallback(g_win, cursorCb);
    glfwSetScrollCallback(g_win, scrollCb);
    glfwSetInputMode(g_win, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    g_in = &in;
    last = glfwGetTime();
    return true;
  }
  void* glProc(const char* name) override { return (void*)glfwGetProcAddress(name); }
  void setCursorVisible(bool v) override {
    if(!g_win || v == cursorShown) return;
    cursorShown = v;
    glfwSetInputMode(g_win, GLFW_CURSOR, v ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
    glfwGetCursorPos(g_win, &g_rawX, &g_rawY);
    in.dx = in.dy = 0;
    // switching to disabled warps the pointer to the window centre, which arrives as one
    // huge mouse delta on the next poll; swallow it so the view never snaps when you unpause
    swallowNext = !v;
  }
  bool cursorShown = false;
  bool swallowNext = false;
  bool g_full = false;
  int winX = 80, winY = 80, winW = 1280, winH = 720;
  void setFullscreen(bool on) override {
    if(!g_win || on == g_full) return;
    if(on){
      GLFWmonitor* mon = glfwGetPrimaryMonitor();
      if(!mon) return;
      const GLFWvidmode* vm = glfwGetVideoMode(mon);
      if(!vm) return;
      glfwGetWindowPos(g_win, &winX, &winY);
      glfwGetWindowSize(g_win, &winW, &winH);
      glfwSetWindowMonitor(g_win, mon, 0, 0, vm->width, vm->height, vm->refreshRate);
    } else {
      glfwSetWindowMonitor(g_win, nullptr, winX, winY, winW, winH, 0);
    }
    g_full = on;
  }
  bool fullscreen() override { return g_full; }
  void setResolution(int w, int h) override {
    if(!g_win || w < 64 || h < 64) return;
    if(g_full){
      GLFWmonitor* mon = glfwGetPrimaryMonitor();
      if(!mon) return;
      const GLFWvidmode* vm = glfwGetVideoMode(mon);
      if(!vm) return;
      glfwSetWindowMonitor(g_win, mon, 0, 0, w, h, vm->refreshRate);
    } else {
      glfwSetWindowSize(g_win, w, h);
    }
  }
  void requestClose() override { if(g_win) glfwSetWindowShouldClose(g_win, GLFW_TRUE); }
  void beginFrame() override {
    in.newFrame();
    glfwPollEvents();
    if(swallowNext){ in.dx = in.dy = 0; glfwGetCursorPos(g_win, &in.mx, &in.my); swallowNext = false; }
    double t = glfwGetTime();
    dt = t - last; if(dt > 0.1) dt = 0.1; last = t;
    int fbw = width, fbh = height;
    glfwGetFramebufferSize(g_win, &fbw, &fbh);
    width = fbw; height = fbh;
    // the UI works in framebuffer pixels; the pointer arrives in window coords
    { int ww = width, wh = height; glfwGetWindowSize(g_win, &ww, &wh);
      in.mx = ww > 0 ? g_rawX * (double)fbw / (double)ww : g_rawX;
      in.my = wh > 0 ? g_rawY * (double)fbh / (double)wh : g_rawY; }
  }
  void endFrame() override {
    if(!g_shot.empty()){ savePng(g_shot.c_str()); g_shot.clear(); }
    glfwSwapBuffers(g_win);
  }
  bool alive() override { return g_win && !glfwWindowShouldClose(g_win); }
  void screenshot(const char* path) override { g_shot = path; }
  void savePng(const char* path){
    std::vector<unsigned char> px((size_t)width * height * 4);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    std::vector<unsigned char> flip((size_t)width * height * 4);
    for(int y = 0; y < height; y++)
      memcpy(&flip[(size_t)y * width * 4], &px[(size_t)(height - 1 - y) * width * 4], (size_t)width * 4);
    stbi_write_png(path, width, height, 4, flip.data(), width * 4);
  }
};
Platform* createPlatform(int, char**){ return new GlfwPlatform(); }
#endif
