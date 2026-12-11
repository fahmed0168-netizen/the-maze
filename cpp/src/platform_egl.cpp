#if !defined(_WIN32)
/* Headless verification platform: EGL surfaceless + Mesa (llvmpipe) so the same game code
   can be rendered and screenshotted without a display or a GPU. */
#include "platform.h"
#include <cstdarg>
#include <cstdio>
#include <glad/egl.h>
#include <glad/gl.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <vector>
#include <string>
#include <unistd.h>
#include <spawn.h>
extern char** environ;
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

typedef void* EGLDisplayH;
typedef void* (*PFN_getPlatformDisplayEXT)(unsigned int, void*, const intptr_t*);
typedef void* (*PFN_getProcAddress)(const char*);
typedef int   (*PFN_getError)(void);

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
#ifndef EGL_CONTEXT_MAJOR_VERSION
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#endif
#ifndef EGL_CONTEXT_OPENGL_PROFILE_MASK
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x00000001
#endif


// ---------------------------------------------------------------- child processes, Linux
struct PosixProc : ChildProc {
  pid_t pid = -1;
  int fd = -1;
  std::string buf;
  bool eof = false;
  bool running() override {
    if(pid <= 0) return !eof;
    int st = 0;
    pid_t r = waitpid(pid, &st, WNOHANG);
    return r == 0;
  }
  int readLine(char* out, int cap) override {
    if(fd < 0) return -1;
    char tmp[512];
    for(;;){
      size_t nl = buf.find('\n');
      if(nl != std::string::npos){
        std::string line = buf.substr(0, nl);
        buf.erase(0, nl + 1);
        if(!line.empty() && line.back() == '\r') line.pop_back();
        snprintf(out, (size_t)cap, "%s", line.c_str());
        return 1;
      }
      ssize_t n = ::read(fd, tmp, sizeof tmp);
      if(n > 0){ buf.append(tmp, (size_t)n); continue; }
      if(n == 0){ eof = true; close(fd); fd = -1; return -1; }
      if(errno == EAGAIN || errno == EWOULDBLOCK) return 0;
      return -1;
    }
  }
  void kill() override {
    if(pid > 0){
      ::kill(-pid, SIGTERM);                 // the whole group: sh and the program it started
      usleep(150000);
      ::kill(-pid, SIGKILL);
      waitpid(pid, nullptr, 0);
      pid = -1;
    }
    if(fd >= 0){ close(fd); fd = -1; }
  }
};

ChildProc* eglSpawnCapture(const char* exe, const char* args){
  int fds[2];
  if(pipe(fds) != 0) return nullptr;
  std::string cmd = std::string(exe) + " " + args;
  /* posix_spawn, not fork: the game runs renderer and audio threads, and a fork in a
     threaded process can leave the child holding a lock it never releases, so the
     program never starts and the pipe stays silent. */
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
  posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
  posix_spawn_file_actions_addclose(&fa, fds[0]);
  posix_spawn_file_actions_addclose(&fa, fds[1]);
  posix_spawnattr_t at;
  posix_spawnattr_init(&at);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&at, 0);
  char* argv[4];
  argv[0] = (char*)"/bin/sh"; argv[1] = (char*)"-c"; argv[2] = (char*)cmd.c_str(); argv[3] = nullptr;
  pid_t pid = -1;
  int rc = posix_spawn(&pid, "/bin/sh", &fa, &at, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&at);
  close(fds[1]);
  if(rc != 0 || pid <= 0){ close(fds[0]); return nullptr; }
  int fl = fcntl(fds[0], F_GETFL, 0);
  fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
  PosixProc* pr = new PosixProc();
  pr->pid = pid;
  pr->fd = fds[0];
  return pr;
}

struct EglPlatform : Platform {
  void* lib = nullptr;
  EGLDisplay dpy = EGL_NO_DISPLAY;
  EGLConfig cfg = nullptr;
  EGLSurface surf = EGL_NO_SURFACE;
  EGLContext ctx = EGL_NO_CONTEXT;
  PFN_getProcAddress getProc = nullptr;
  unsigned fbo = 0, colorTex = 0, depthRb = 0;
  double t0 = 0;

  struct InEntry { int frame = 0, kind = 0, a = 0, b = 0; };
  long frameNo = 0;

  bool init(int w, int h, const char* title) override {
    (void)title;
    width = w; height = h;
    lib = dlopen("libEGL.so.1", RTLD_NOW);
    if(!lib){ fprintf(stderr, "cannot open libEGL.so.1\n"); return false; }
    getProc = (PFN_getProcAddress)dlsym(lib, "eglGetProcAddress");
    auto getDisplay = (void* (*)(void*))dlsym(lib, "eglGetDisplay");
    auto gpd = (PFN_getPlatformDisplayEXT)dlsym(lib, "eglGetPlatformDisplayEXT");
    if(gpd) dpy = (EGLDisplay)gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if(dpy == EGL_NO_DISPLAY && getDisplay) dpy = (EGLDisplay)getDisplay(EGL_DEFAULT_DISPLAY);
    if(dpy == EGL_NO_DISPLAY){ fprintf(stderr, "no EGL display\n"); return false; }
    /* eglInitialize has to happen before glad loads the rest: glad asks the display for
       its version string, and an uninitialised display makes that dereference null. */
    typedef int (*PFN_init)(void*, int*, int*);
    auto initFn = (PFN_init)dlsym(lib, "eglInitialize");
    auto errFn = (PFN_getError)dlsym(lib, "eglGetError");
    EGLint major = 0, minor = 0;
    if(!initFn || !initFn(dpy, &major, &minor)){
      fprintf(stderr, "eglInitialize failed err=0x%x\n", errFn ? (unsigned)errFn() : 0u);
      return false;
    }
    fprintf(stderr, "EGL %d.%d\n", (int)major, (int)minor);
    if(!gladLoadEGLUserPtr(dpy, (GLADuserptrloadfunc)([](void* h, const char* n) -> GLADapiproc {
          return (GLADapiproc)dlsym(h, n);
        }), lib)){ fprintf(stderr, "gladLoadEGL failed\n"); return false; }
    if(!eglBindAPI(EGL_OPENGL_API)){ fprintf(stderr, "eglBindAPI(OpenGL) failed\n"); return false; }
    EGLint cfgAttr[] = {
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
      EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
      EGL_DEPTH_SIZE, 24, EGL_NONE
    };
    EGLint ncfg = 0;
    if(!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &ncfg) || ncfg < 1){ fprintf(stderr, "no EGL config\n"); return false; }
    EGLint pb[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE };
    surf = eglCreatePbufferSurface(dpy, cfg, pb);
    if(surf == EGL_NO_SURFACE){ fprintf(stderr, "pbuffer failed\n"); return false; }
    EGLint ctxAttr[] = {
      EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
      EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
      EGL_NONE
    };
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if(ctx == EGL_NO_CONTEXT){ fprintf(stderr, "no GL 3.3 core context\n"); return false; }
    if(!eglMakeCurrent(dpy, surf, surf, ctx)){ fprintf(stderr, "makeCurrent failed\n"); return false; }
    if(!gladLoadGLUserPtr((GLADuserptrloadfunc)([](void* p, const char* n) -> GLADapiproc {
          PFN_getProcAddress gp = (PFN_getProcAddress)p;
          return (GLADapiproc)gp(n);
        }), (void*)getProc)){ fprintf(stderr, "gladLoadGL failed\n"); return false; }
    fprintf(stderr, "GL %s | %s\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));

    glGenTextures(1, &colorTex);
    glBindTexture(GL_TEXTURE_2D, colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthRb);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE){ fprintf(stderr, "FBO incomplete\n"); return false; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    t0 = (double)clock() / CLOCKS_PER_SEC;
    return true;
  }
  ChildProc* spawnCapture(const char* exe, const char* args) override { return eglSpawnCapture(exe, args); }
  bool clipboardText(char* out, int cap) override { (void)out; (void)cap; return false; }
  void setClipboardText(const char* s) override { (void)s; }
  unsigned targetFbo() override { return fbo; }
  bool headless() override { return true; }
  void* glProc(const char* name) override { return getProc ? (void*)getProc(name) : nullptr; }
  void beginFrame() override {
    in.newFrame();
    dt = 1.0 / 60.0;
    // Capture-only input script, for driving a real playthrough in the headless harness. It lives in
    // this file only, so no shipped build (GLFW on Windows, Android on the phone) can ever read it.
    // Format, one entry per line:  FRAME KEY STATE   (STATE 1 = down, 0 = up)
    //                              FRAME mouse DX DY  (look delta in pixels)
    //                              FRAME click STATE  (left mouse button)
    static bool loaded = false;
    static std::vector<InEntry> script;
    if(!loaded){
      loaded = true;
      if(const char* path = getenv("MAZE_INPUT")){
        FILE* f = fopen(path, "r");
        if(f){
          char line[256];
          while(fgets(line, sizeof line, f)){
            if(line[0] == '#' || line[0] == '\n') continue;
            int fr = -1, a = 0, b = 0; char what[16] = {0};
            if(sscanf(line, "%d %15s %d %d", &fr, what, &a, &b) < 3) continue;
            InEntry e; e.frame = fr;
            if(!strcmp(what, "mouse")){ e.kind = 1; e.a = a; e.b = b; }
            else if(!strcmp(what, "look")){ e.kind = 3; e.a = a; e.b = b; }
            else if(!strcmp(what, "click")){ e.kind = 2; e.a = a; }
            else { e.kind = 0; e.a = atoi(what); e.b = a; }
            script.push_back(e);
          }
          fclose(f);
          fprintf(stderr, "input script: %d entries from %s\n", (int)script.size(), path);
        }
      }
    }
    for(const InEntry& e : script){
      if(e.frame != frameNo) continue;
      if(e.kind == 0){ in.down[e.a & 511] = (e.b != 0); if(e.b) in.pressed[e.a & 511] = true; }
      else if(e.kind == 1){ in.mx = e.a; in.my = e.b; }
      else if(e.kind == 3){ in.dx += e.a; in.dy += e.b; }
      else { in.mouse[0] = (e.a != 0); if(e.a) in.mousePressed[0] = true; }
    }
    frameNo++;
  }
  void endFrame() override {
    /* MAZE_PACE=1 runs the headless loop at a real 60 Hz: two copies on one machine, plus the
       tunnel, need the same headroom they would have on a desktop. */
    if(getenv("MAZE_PACE")) usleep(16000);
  }
  bool alive() override { return true; }
  void screenshot(const char* path) override {
    std::vector<unsigned char> px((size_t)width * height * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    std::vector<unsigned char> flip((size_t)width * height * 4);
    for(int y = 0; y < height; y++)
      memcpy(&flip[(size_t)y * width * 4], &px[(size_t)(height - 1 - y) * width * 4], (size_t)width * 4);
    stbi_write_png(path, width, height, 4, flip.data(), width * 4);
    fprintf(stderr, "screenshot %s\n", path);
  }
};
Platform* createPlatform(int, char**){ return new EglPlatform(); }
#endif

// the game's log lines: on this platform they go to stderr, which is where the harness reads them
void mazeGameLog(const char* fmt, ...){
  char b[512];
  va_list ap; va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  fprintf(stderr, "%s\n", b);
}
