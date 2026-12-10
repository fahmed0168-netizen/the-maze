#if !defined(_WIN32)
/* Headless OpenGL ES 2.0 platform: the mobile target, rendered here with Mesa's ES 2.0 driver so the
   same game code can be checked without a phone. Same job as platform_egl.cpp, ES 2.0 context instead
   of GL 3.3 core, plus the compatibility layer in gles2_gl.cpp. */
#include "platform.h"
#include <cstdarg>
#include <cstdio>
#include <glad/egl.h>
#include <glad/gl.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <vector>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "gles2_gl.h"
#include <cstdlib>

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

struct EglEs2Platform : Platform {
  void* lib = nullptr;
  EGLDisplay dpy = EGL_NO_DISPLAY;
  EGLConfig cfg = nullptr;
  EGLSurface surf = EGL_NO_SURFACE;
  EGLContext ctx = EGL_NO_CONTEXT;
  PFN_getProcAddress getProc = nullptr;
  unsigned fbo = 0, colorTex = 0, depthRb = 0;
  double t0 = 0;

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
    if(!eglBindAPI(EGL_OPENGL_ES_API)){ fprintf(stderr, "eglBindAPI(OpenGL ES) failed\n"); return false; }
    EGLint cfgAttr[] = {
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
      EGL_DEPTH_SIZE, 24, EGL_NONE
    };
    EGLint ncfg = 0;
    if(!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &ncfg) || ncfg < 1){ fprintf(stderr, "no EGL config\n"); return false; }
    EGLint pb[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE };
    surf = eglCreatePbufferSurface(dpy, cfg, pb);
    if(surf == EGL_NO_SURFACE){ fprintf(stderr, "pbuffer failed\n"); return false; }
    EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if(ctx == EGL_NO_CONTEXT){ fprintf(stderr, "no OpenGL ES 2.0 context\n"); return false; }
    if(!eglMakeCurrent(dpy, surf, surf, ctx)){ fprintf(stderr, "makeCurrent failed\n"); return false; }
    if(!gladLoadGLUserPtr((GLADuserptrloadfunc)([](void* p, const char* n) -> GLADapiproc {
          PFN_getProcAddress gp = (PFN_getProcAddress)p;
          return mazeGLES2Resolve(n, (GLADapiproc)gp(n));
        }), (void*)getProc)){ fprintf(stderr, "gladLoadGL failed\n"); return false; }
    fprintf(stderr, "GL %s | %s\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
    fprintf(stderr, "gles2: glad_glShaderSource now %p\n", (void*)glad_glShaderSource);
    mazeGLES2SelfCheck();

    glGenTextures(1, &colorTex);
    glBindTexture(GL_TEXTURE_2D, colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* GL_DEPTH24_STENCIL8_OES */, w, h);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthRb);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE){ fprintf(stderr, "FBO incomplete\n"); return false; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    t0 = (double)clock() / CLOCKS_PER_SEC;
    return true;
  }
  unsigned targetFbo() override { return fbo; }
  bool headless() override { return true; }
  // main.cpp loads glad a second time through this hook, so the ES 2.0 shims have to be applied here
  // too, or that second load overwrites them with the plain entry points.
  void* glProc(const char* name) override {
    if(!getProc || !name) return nullptr;
    return (void*)mazeGLES2Resolve(name, (GLADapiproc)getProc(name));
  }
  void beginFrame() override {
    in.newFrame();
    dt = 1.0 / 60.0;
  }
  void selfTest(){
    static const char* vs = "attribute vec2 aPos; void main(){ gl_Position = vec4(aPos, 0.0, 1.0); }";
    static const char* fs = "precision mediump float; void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }";
    GLuint v = glCreateShader(GL_VERTEX_SHADER); glShaderSource(v, 1, &vs, nullptr); glCompileShader(v);
    GLuint f = glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(f, 1, &fs, nullptr); glCompileShader(f);
    GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    GLuint buf = 0; glGenBuffers(1, &buf); glBindBuffer(GL_ARRAY_BUFFER, buf);
    float verts[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, height);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f); glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(p);
    GLint loc = glGetAttribLocation(p, "aPos");
    glEnableVertexAttribArray(loc);
    glVertexAttribPointer(loc, 2, GL_FLOAT, GL_FALSE, 0, (const void*)0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLenum err = glGetError();
    unsigned char px[4] = {0,0,0,0};
    glReadPixels(width/2, height/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fprintf(stderr, "selftest: link=%d err=0x%x center=%d,%d,%d,%d\n", (int)ok, (unsigned)err, px[0], px[1], px[2], px[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }

  void endFrame() override {
    { static bool once=false; if(!once && getenv("MAZE_GLES2_SELFTEST")){ once=true; selfTest(); } }
    if(getenv("MAZE_GLES2_CLEAR_TEST")){
      glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
    }
    if(getenv("MAZE_GLES2_PROBE")){
      glBindFramebuffer(GL_FRAMEBUFFER, fbo);
      unsigned char px[4] = {0,0,0,0};
      glReadPixels(width/2, height/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      fprintf(stderr, "probe: target center=%d,%d,%d,%d err=0x%x\n", px[0],px[1],px[2],px[3], (unsigned)glGetError());
    }
    if(getenv("MAZE_GLES2_TRACE")){
      GLenum e = glGetError();
      if(e) fprintf(stderr, "gles2: glGetError 0x%x\n", (unsigned)e);
    }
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
    if(getenv("MAZE_GLES2_PROBE")) fprintf(stderr, "probe: shot read center=%d,%d,%d,%d\n", px[(size_t)(height/2)*width*4 + width/2*4], px[(size_t)(height/2)*width*4 + width/2*4+1], px[(size_t)(height/2)*width*4 + width/2*4+2], px[(size_t)(height/2)*width*4 + width/2*4+3]);
    stbi_write_png(path, width, height, 4, flip.data(), width * 4);
    fprintf(stderr, "screenshot %s\n", path);
  }
};
Platform* createPlatform(int, char**){ return new EglEs2Platform(); }
#endif

// the game's log lines: on this platform they go to stderr, which is where the harness reads them
void mazeGameLog(const char* fmt, ...){
  char b[512];
  va_list ap; va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  fprintf(stderr, "%s\n", b);
}
