// MAZEBOUND - Android platform layer.
//
// Same contract as platform_egl.cpp / platform_egl_es2.cpp: a window, an OpenGL ES 2.0 context, input
// and a place to read assets from. Nothing here knows anything about the game.
//
// Assets live inside the APK, which the C++ side cannot open as files, so on first start they are
// unpacked once into the app's private directory and assetRoot() points there afterwards.
#include "platform.h"
#include "gles2_gl.h"
#include <glad/gl.h>
#include <android_native_app_glue.h>
#include <android/asset_manager.h>
#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include "font3x5.h"
#include "mobileui.h"
#include "settings.h"
#include <sys/stat.h>
#include <signal.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdarg>
#include <sys/time.h>
#include <unistd.h>

#ifndef MAZE_MOBILE_VERSION
#define MAZE_MOBILE_VERSION "3.19.46-mobile-16"
#endif

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  "MAZEBOUND", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MAZEBOUND", __VA_ARGS__)


namespace {

// ---------------------------------------------------------------- talking back to Java
// A failure before a GL surface exists cannot be drawn by us, so it goes to the Java activity,
// which puts the text on screen.
static JavaVM* g_vm = nullptr;

void logLine(const char* fmt, ...);
void javaFatal(const char* msg){
  logLine("NATIVE FATAL %s", msg);
  if(!g_vm) return;
  JNIEnv* env = nullptr;
  bool attached = false;
  if(g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK){
    if(g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    attached = true;
  }
  jclass cls = env->FindClass("net/fahmed/mazebound/MazeActivity");
  if(cls){
    jmethodID mid = env->GetStaticMethodID(cls, "fatal", "(Ljava/lang/String;)V");
    if(mid){
      jstring s = env->NewStringUTF(msg);
      env->CallStaticVoidMethod(cls, mid, s);
      if(env->ExceptionCheck()) env->ExceptionClear();
      env->DeleteLocalRef(s);
    }
  }
  if(attached) g_vm->DetachCurrentThread();
}

// ---------------------------------------------------------------- log file he can send
// Lives in the app's private files directory, next to the unpacked assets, so a file manager
// can reach it without root.
static std::string g_logPath;
static int g_logFd = -1;

void logLine(const char* fmt, ...){
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  __android_log_print(ANDROID_LOG_INFO, "MAZEBOUND", "%s", buf);
  if(g_logFd >= 0){
    struct timeval tv; gettimeofday(&tv, nullptr);
    char line[1200];
    int n = snprintf(line, sizeof line, "[%ld.%03ld] %s\n", (long)tv.tv_sec, (long)(tv.tv_usec / 1000), buf);
    if(n > 0){
      ssize_t w = write(g_logFd, line, (size_t)n);
      (void)w;
      fsync(g_logFd);            // on the disk before the next line, so a crash cannot swallow the last one
    }
  }
}

// A crash cannot format strings safely, so the handler writes one fixed line and stops.
static void crashHandler(int sig){
  const char* m = (sig == SIGSEGV) ? "FATAL: segmentation fault\n"
                : (sig == SIGABRT) ? "FATAL: abort\n"
                : (sig == SIGFPE)  ? "FATAL: arithmetic fault\n"
                :                    "FATAL: bus error\n";
  if(g_logFd >= 0){ ssize_t w = write(g_logFd, m, strlen(m)); (void)w; }
  signal(sig, SIG_DFL);
  raise(sig);
}

// ---------------------------------------------------------------- on-screen error page
// Nothing here depends on the game: a shader, a vertex buffer and the 3x5 font. If the game
// cannot start, this is what he sees instead of a black screen.
struct ErrorScreen {
  GLuint prog = 0, vbo = 0, vao = 0;
  bool ready = false;

  void init(){
    static const char* vs =
      "attribute vec2 aPos; attribute vec3 aCol; varying vec3 vCol;"
      "void main(){ vCol = aCol; gl_Position = vec4(aPos, 0.0, 1.0); }";
    static const char* fs =
      "precision mediump float; varying vec3 vCol;"
      "void main(){ gl_FragColor = vec4(vCol, 1.0); }";
    GLuint v = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(v, 1, &vs, nullptr); glCompileShader(v);
    GLuint f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(f, 1, &fs, nullptr); glCompileShader(f);
    prog = glCreateProgram();
    glAttachShader(prog, v); glAttachShader(prog, f);
    glBindAttribLocation(prog, 0, "aPos");
    glBindAttribLocation(prog, 1, "aCol");
    glLinkProgram(prog);
    GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    ready = ok != 0;
    if(!ready) return;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, 4096 * 5 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(2 * sizeof(float)));
    glBindVertexArray(0);
  }

  void rect(std::vector<float>& out, float x, float y, float w, float h, float r, float g, float b){
    float v[30] = { x,y,r,g,b,  x+w,y,r,g,b,  x+w,y+h,r,g,b,  x,y,r,g,b,  x+w,y+h,r,g,b,  x,y+h,r,g,b };
    for(int i = 0; i < 30; i++) out.push_back(v[i]);
  }

  void text(std::vector<float>& out, float x, float y, float px, const char* s, float r, float g, float b){
    for(const char* c = s; *c; c++){
      const char* hit = strchr(kFontChars, *c);
      int idx = hit ? (int)(hit - kFontChars) : (int)strlen(kFontChars) - 1;
      const unsigned char* rows = kFontGlyphs[idx];
      for(int ry = 0; ry < 5; ry++)
        for(int rx = 0; rx < 3; rx++)
          if(rows[ry] & (1 << (2 - rx))) rect(out, x + rx * px, y + (4 - ry) * px, px, px, r, g, b);
      x += 4 * px;
    }
  }

  // Draws the message on a red field and returns; the caller keeps the frame up.
  void draw(int w, int h, const char* l1, const char* l2, const char* l3){
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
    glClearColor(0.45f, 0.02f, 0.02f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if(!ready) return;
    std::vector<float> v;
    float px = (float)h / 64.0f;
    if(px < 3.0f) px = 3.0f;
    float y1 = (float)h * 0.58f, y2 = (float)h * 0.44f, y3 = (float)h * 0.28f;
    text(v, (float)w * 0.08f, y1, px * 1.6f, l1, 1, 1, 1);
    text(v, (float)w * 0.08f, y2, px * 1.1f, l2, 1, 0.92f, 0.92f);
    text(v, (float)w * 0.08f, y3, px * 0.9f, l3, 1, 0.8f, 0.8f);
    glUseProgram(prog);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(v.size() * sizeof(float)), v.data());
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(v.size() / 5));
    glBindVertexArray(0);
  }
};

}  // namespace

namespace {

// ---------------------------------------------------------------- assets out of the APK
bool copyAsset(AAssetManager* mgr, const std::string& name, const std::string& dest){
  AAsset* a = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
  if(!a) return false;
  FILE* f = fopen(dest.c_str(), "wb");
  if(!f){ AAsset_close(a); return false; }
  char buf[65536];
  int n;
  long total = 0;
  while((n = AAsset_read(a, buf, sizeof buf)) > 0){
    if(fwrite(buf, 1, (size_t)n, f) != (size_t)n) break;
    total += n;
  }
  AAsset_close(a);
  if(fclose(f) != 0) return false;
  return total > 0;
}

// AAssetDir_getNextFileName lists files only - it never returns a directory name - so a listing walk
// cannot find a subdirectory on its own. Every subdirectory is named explicitly as well.
static const char* kAssetSubdirs[] = { "audio", "audio/steps", "cutscene", "models", "steps", "textures" };

int copyAssetTree(AAssetManager* mgr, const std::string& from, const std::string& to, int depth){
  if(depth > 6) return 0;
  AAssetDir* d = AAssetManager_openDir(mgr, from.c_str());
  if(!d) return 0;
  mkdir(to.c_str(), 0755);
  int copied = 0;
  const char* leaf;
  while((leaf = AAssetDir_getNextFileName(d)) != nullptr){
    std::string src = from.empty() ? std::string(leaf) : from + "/" + leaf;
    std::string dst = to + "/" + leaf;
    if(copyAsset(mgr, src, dst)) copied++;
  }
  AAssetDir_close(d);
  return copied;
}

// AAssetManager paths are relative to the assets folder on every NDK this has run on, but the
// "assets/" prefix is common enough in examples that both are tried and the log says which one worked.
int unpackEverything(AAssetManager* mgr, const std::string& assetsDir, std::string& rootUsed){
  static const char* roots[] = { "", "assets" };
  for(int r = 0; r < 2; r++){
    const std::string rootName = roots[r];
    int copied = copyAssetTree(mgr, rootName, assetsDir, 0);
    for(size_t i = 0; i < sizeof(kAssetSubdirs) / sizeof(kAssetSubdirs[0]); i++){
      std::string sub = kAssetSubdirs[i];
      std::string from = rootName.empty() ? sub : rootName + "/" + sub;
      copied += copyAssetTree(mgr, from, assetsDir + "/" + sub, 0);
    }
    logLine("unpack attempt %d, asset root \"%s\": %d files", r + 1, rootName.c_str(), copied);
    if(copied > 0){ rootUsed = rootName; return copied; }
  }
  return 0;
}

// ---------------------------------------------------------------- platform
struct AndroidPlatform : Platform {
  android_app* app = nullptr;
  EGLDisplay dpy = EGL_NO_DISPLAY;
  EGLSurface surf = EGL_NO_SURFACE;
  EGLContext ctx = EGL_NO_CONTEXT;
  std::string root;
  double lastT = 0;
  bool windowReady = false;
  bool firstFrameSizeLogged = false;
  bool closeRequested = false;

  // The window is not permanent. Android tears the native window down and hands over a new one when
  // the activity's window attributes change - the system-ui flags that hide the bars are one of those
  // changes - and it does the same on a configuration change. The EGL surface belongs to the window it
  // was created on, so a new window means the old surface can no longer present anything: the game keeps
  // running frames and swapping into nothing, which is exactly what mobile-9 showed on the phone (a
  // black screen with the log running). These keep track of the window the surface belongs to, and a
  // failed swap rebuilds the surface instead of drawing into the void.
  EGLConfig cfg = nullptr;
  EGLNativeWindowType surfWin = nullptr;
  int swapFails = 0;
  int surfaceRebuilds = 0;
  int framesSwapped = 0;

  // create (or recreate) the window surface on the current window and make it current. The GL context
  // survives, so every texture, buffer and program the game has built stays valid.
  bool createSurface(){
    if(!app || !app->window || cfg == nullptr || ctx == EGL_NO_CONTEXT) return false;
    if(surf != EGL_NO_SURFACE){
      eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      eglDestroySurface(dpy, surf);
      surf = EGL_NO_SURFACE;
    }
    EGLint fmt = 0;
    eglGetConfigAttrib(dpy, cfg, EGL_NATIVE_VISUAL_ID, &fmt);
    ANativeWindow_setBuffersGeometry(app->window, 0, 0, fmt);
    surf = eglCreateWindowSurface(dpy, cfg, app->window, nullptr);
    if(surf == EGL_NO_SURFACE){ logLine("surface create failed, egl error 0x%x", eglGetError()); return false; }
    if(!eglMakeCurrent(dpy, surf, surf, ctx)){
      logLine("eglMakeCurrent failed after surface create, egl error 0x%x", eglGetError());
      eglDestroySurface(dpy, surf); surf = EGL_NO_SURFACE; return false;
    }
    surfWin = app->window;
    EGLint sw = 0, sh = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &sw);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &sh);
    if(sw > 0 && sh > 0){ width = sw; height = sh; }
    swapFails = 0;
    return true;
  }

  // touch state: the left half is a stick, the right half is the look area
  int stickId = -1, lookId = -1;
  float stickX = 0, stickY = 0;      // origin of the stick, in pixels
  float lookLX = 0, lookLY = 0;

  bool init(int w, int h, const char* title) override {
    (void)title;
    width = w; height = h;

    // one-time unpack of the APK assets into the private directory
    // the game builds paths as assetRoot + "assets/...", so the root is the folder that CONTAINS assets
    const char* dataDir = app->activity->internalDataPath;
    std::string assetsDir = std::string(dataDir) + "/assets";
    struct stat st;
    // a sentinel: if these two are missing the unpack never finished (an earlier build only copied
    // the files at the top of the asset folder), so unpack again
    std::string sentinel1 = assetsDir + "/models/key.obj";
    std::string sentinel2 = assetsDir + "/textures/floor.jpg";
    bool needUnpack = stat(assetsDir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) ||
                      stat(sentinel1.c_str(), &st) != 0 || stat(sentinel2.c_str(), &st) != 0;
    if(needUnpack){
      logLine("unpacking assets into %s", assetsDir.c_str());
      mkdir(assetsDir.c_str(), 0755);
      std::string rootUsed;
      int copied = unpackEverything(app->activity->assetManager, assetsDir, rootUsed);
      logLine("unpack wrote %d files from asset root \"%s\"", copied, rootUsed.c_str());
      logLine("unpack done, key.obj %s, floor.jpg %s",
              stat(sentinel1.c_str(), &st) == 0 ? "present" : "MISSING",
              stat(sentinel2.c_str(), &st) == 0 ? "present" : "MISSING");
    }
    root = std::string(dataDir) + "/";

    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(dpy == EGL_NO_DISPLAY) return false;
    if(!eglInitialize(dpy, nullptr, nullptr)) return false;

    const EGLint cfgAttr[] = {
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
      EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0,
      EGL_DEPTH_SIZE, 24,
      EGL_NONE
    };
    EGLint n = 0;
    if(!eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n) || n < 1) return false;

    const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if(ctx == EGL_NO_CONTEXT) return false;
    if(!createSurface()) return false;

    LOGI("ES context up, surface %dx%d, assets at %s", width, height, root.c_str());

    struct timeval tv; gettimeofday(&tv, nullptr);
    lastT = (double)tv.tv_sec + (double)tv.tv_usec * 1e-6;
    return true;
  }

  // glad asks here for every entry point. Two things have to happen: a function the driver does not
  // export has to come back non-null where ES 2.0 needs a stand-in (VAO, blit, multisample storage,
  // the shader dialect), and eglGetProcAddress alone can miss core functions on some drivers. Mobile-5
  // handed glad the raw pointer and never went through mazeGLES2Resolve, so glGenVertexArrays was a
  // null pointer on the phone and the game died on its first buffer setup.
  void* glProc(const char* name) override {
    return (void*)mazeGLES2Resolve(name, (GLADapiproc)mazeGLES2DriverSym(name));
  }

  void pumpEvents(){
    int events;
    struct android_poll_source* source;
    while(ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0){
      if(source) source->process(app, source);
      if(app->destroyRequested){ closeRequested = true; break; }
    }
    if(app->window && !windowReady){ windowReady = true; }
  }

  // Android reports touches in pixels with the origin at the top left, which is what the game expects.
  // The on-screen controls are drawn by the game from the table in mobileui.h and hit-tested here from
  // that same table, so a button is exactly where it looks.
  enum { BTN_NONE = 0, BTN_SLOT = 900 };
  int btnForPointer[8] = {};
  int slotForPointer[8] = {};
  bool latched[32] = {};        // toggle buttons (run, zoom) keep their state between taps

  // the stick is slot 0 of the live layout, so moving it in the editor moves it here too
  // radii are a fraction of the short side, the same number the game draws with
  static float radPx(float r, float W, float H){ return r * (W < H ? W : H); }

  static bool inStick(float x, float y, float W, float H){
    const mobileui::Layout& L = mobileui::live();
    float dx = x - L.x[0] * W, dy = y - L.y[0] * H, r = radPx(L.r[0], W, H);
    return dx * dx + dy * dy <= r * r;
  }

  int controlAt(float x, float y, int& slot){
    const float W = (float)width, H = (float)height;
    slot = -1;
    // the smallest control under the finger wins, so a button he drops on top of a bigger one still
    // answers: with a movable layout two circles can overlap and the small one has to stay reachable
    const mobileui::Layout& L = mobileui::live();
    int best = -1; float bestR = 1e9f;
    for(int i = 0; i < mobileui::buttonCount; i++){
      float dx = x - L.x[i + 1] * W, dy = y - L.y[i + 1] * H, r = radPx(L.r[i + 1], W, H);
      if(dx * dx + dy * dy <= r * r && r < bestR){ best = i; bestR = r; }
    }
    if(best >= 0) return mobileui::buttons[best].action;
    // the pack bar: a tap on a slot picks that slot
    const float sz = mobileui::packSlot * W, gap = mobileui::packGap * W;
    const float x0 = mobileui::packLeft() * W, y0 = H - mobileui::packBottom * H - sz;
    if(y >= y0 && y <= y0 + sz){
      for(int i = 0; i < 4; i++){
        float bx = x0 + (float)i * (sz + gap);
        if(x >= bx && x <= bx + sz){ slot = i; return BTN_SLOT; }
      }
    }
    return BTN_NONE;
  }

  // An on-screen button is not a key code, it names a game action, and the game's own settings say
  // which key (or mouse button) that action is bound to. mobile-10 wrote the default codes in directly,
  // so a binding that is not the default made a button dead while its highlight still worked. The game
  // fills Input::keyForAction from Settings::keys every frame, so a rebind moves the button with it.
  static int settingsAction(int ctl){
    switch(ctl){
      case mobileui::A_USE:    return A_INTERACT;
      case mobileui::A_THROW:  return A_THROW;
      case mobileui::A_JUMP:   return A_JUMP;
      case mobileui::A_CROUCH: return A_CROUCH;
      case mobileui::A_RUN:    return A_RUN;
      case mobileui::A_ZOOM:   return A_ZOOM;
      case mobileui::A_LIGHT:  return A_FLASH;
      case mobileui::A_MAP:    return A_DEVICE;
      case mobileui::A_PAUSE:  return A_PAUSE;
      case mobileui::A_PEEK_L: return A_PEEK_L;
      case mobileui::A_PEEK_R: return A_PEEK_R;
      default: return -1;
    }
  }

  static const char* controlName(int ctl){
    switch(ctl){
      case mobileui::A_USE:    return "USE";
      case mobileui::A_THROW:  return "THROW";
      case mobileui::A_JUMP:   return "JUMP";
      case mobileui::A_CROUCH: return "CRCH";
      case mobileui::A_RUN:    return "RUN";
      case mobileui::A_ZOOM:   return "ZOOM";
      case mobileui::A_LIGHT:  return "LIGHT";
      case mobileui::A_MAP:    return "MAP";
      case mobileui::A_PAUSE:  return "PAUSE";
      case mobileui::A_PEEK_L: return "PEEK_L";
      case mobileui::A_PEEK_R: return "PEEK_R";
      case mobileui::A_INV:    return "INV";
      case BTN_SLOT:           return "SLOT";
      default: return "none";
    }
  }

  // Write one button state into the input the game reads. Held buttons keep the key down (crouch, and
  // jump as well as its edge, because the game reads the jump key held for holding breath), the two
  // latch buttons flip it, and everything else also raises the edge the game polls for.
  void setControl(int ctl, int slot, bool down){
    if(ctl == BTN_SLOT){
      if(!down || slot < 0 || slot > 3) return;
      int k = in.keyForAction[A_SLOT1 + slot];
      if(k == 0) k = ACTION_DEFAULT_KEYS[A_SLOT1 + slot];
      if(k > 0 && k < 512) in.pressed[k] = true;
      logLine("tap: slot %d -> key %d", slot + 1, k);
      return;
    }
    if(ctl == mobileui::A_INV){
      if(down){ in.packToggle = true; logLine("tap: INV -> pack toggle"); }
      return;
    }
    const int a = settingsAction(ctl);
    if(a < 0) return;
    int k = in.keyForAction[a];
    if(k == 0) k = ACTION_DEFAULT_KEYS[a];
    const bool latch = (ctl == mobileui::A_RUN || ctl == mobileui::A_ZOOM);
    // the action channel: this finger, on this control, is the only thing that raises the action.
    // Whatever the key or mouse binding says is irrelevant on a touch screen, which is how a tap or a
    // look-drag used to reach the throw.
    if(a >= 0 && a < 32){
      if(latch){ if(down){ in.actDown[a] = !in.actDown[a]; in.actPressed[a] = true; } }
      else { in.actDown[a] = down; if(down) in.actPressed[a] = true; }
    }
    if(k < 0){
      const int b = -k - 1;
      if(b >= 0 && b < 3){
        if(latch){ if(down) in.mouse[b] = !in.mouse[b]; }
        else { in.mouse[b] = down; if(down) in.mousePressed[b] = true; }
      }
    } else if(k < 512){
      if(latch){ if(down) in.down[k] = !in.down[k]; }
      else { in.down[k] = down; if(down) in.pressed[k] = true; }
    }
    if(down) logLine("tap: %s -> action %d, key %d", controlName(ctl), a, k);
  }

  bool touchControls = false;      // set by the game: true only while a run is being played
  void setTouchControls(bool on) override { touchControls = on; }

  void handleTouch(int32_t action, int32_t pointerIndex, float x, float y, int32_t pointerId){
    // the game hit-tests its own UI against this, so it has to follow the finger
    in.mx = x; in.my = y;
    const float W = (float)width, H = (float)height;
    int32_t a = action & AMOTION_EVENT_ACTION_MASK;
    int pidx = pointerId & 7;
    if(a == AMOTION_EVENT_ACTION_DOWN || a == AMOTION_EVENT_ACTION_POINTER_DOWN){
      int slot = -1;
      int ctl = touchControls ? controlAt(x, y, slot) : BTN_NONE;   // menus get the pointer, not the stick
      logLine("tap down at %.0f,%.0f surface %dx%d -> %s", x, y, width, height, controlName(ctl));
      if(ctl != BTN_NONE){
        btnForPointer[pidx] = ctl;
        slotForPointer[pidx] = slot;
        setControl(ctl, slot, true);
        return;
      }
      if(touchControls && inStick(x, y, W, H) && stickId < 0){ stickId = pointerId; return; }
      if(lookId < 0){ lookId = pointerId; lookLX = x; lookLY = y; in.mouse[0] = true; }
    } else if(a == AMOTION_EVENT_ACTION_MOVE){
      if(pointerId == stickId){
        const mobileui::Layout& SL = mobileui::live();
        float sr = radPx(SL.r[0], W, H);
        float dx = (x - SL.x[0] * W) / sr;
        float dy = (y - SL.y[0] * H) / sr;
        if(dx < -1.0f) dx = -1.0f;
        if(dx > 1.0f) dx = 1.0f;
        if(dy < -1.0f) dy = -1.0f;
        if(dy > 1.0f) dy = 1.0f;
        const float dead = 0.22f;
        bool nw = dy < -dead, ns = dy > dead, na = dx < -dead, nd = dx > dead;
        if(nw != in.down['W'] || ns != in.down['S'] || na != in.down['A'] || nd != in.down['D'])
          logLine("stick: %s%s%s%s", nw ? "W" : "", ns ? "S" : "", na ? "A" : "", nd ? "D" : "");
        in.down['W'] = nw;
        in.down['S'] = ns;
        in.down['A'] = na;
        in.down['D'] = nd;
      } else if(pointerId == lookId){
        in.dx += (x - lookLX) * 1.0;
        in.dy += (y - lookLY) * 1.0;
        lookLX = x; lookLY = y;
      }
    } else if(a == AMOTION_EVENT_ACTION_UP || a == AMOTION_EVENT_ACTION_POINTER_UP ||
              a == AMOTION_EVENT_ACTION_CANCEL){
      if(btnForPointer[pidx]){
        logLine("tap up on %s", controlName(btnForPointer[pidx]));
        setControl(btnForPointer[pidx], slotForPointer[pidx], false);
        btnForPointer[pidx] = 0;
        slotForPointer[pidx] = -1;
        return;
      }
      if(pointerId == stickId){
        stickId = -1;
        in.down['W'] = in.down['S'] = in.down['A'] = in.down['D'] = false;
      } else if(pointerId == lookId){
        // a tap on the look area that did not drag is a use/interact press, same as the USE button
        in.mouse[0] = false;
        if(a != AMOTION_EVENT_ACTION_CANCEL) in.mousePressed[0] = true;
        lookId = -1;
      }
    }
    (void)pointerIndex;
  }

  int32_t onInput(AInputEvent* e){
    int32_t type = AInputEvent_getType(e);
    if(type == AINPUT_EVENT_TYPE_MOTION){
      int32_t a = AMotionEvent_getAction(e);
      int32_t idx = (a & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
      int32_t count = AMotionEvent_getPointerCount(e);
      if((a & AMOTION_EVENT_ACTION_MASK) == AMOTION_EVENT_ACTION_MOVE){
        for(int32_t i = 0; i < count; i++)
          handleTouch(a, i, AMotionEvent_getX(e, i), AMotionEvent_getY(e, i), AMotionEvent_getPointerId(e, i));
      } else {
        handleTouch(a, idx, AMotionEvent_getX(e, idx), AMotionEvent_getY(e, idx), AMotionEvent_getPointerId(e, idx));
      }
      return 1;
    }
    if(type == AINPUT_EVENT_TYPE_KEY){
      int32_t code = AKeyEvent_getKeyCode(e);
      int32_t act = AKeyEvent_getAction(e);
      int key = 0;
      if(code == AKEYCODE_BACK) key = 27;             // escape
      else if(code == AKEYCODE_DPAD_UP) key = 'W';
      else if(code == AKEYCODE_DPAD_DOWN) key = 'S';
      else if(code == AKEYCODE_DPAD_LEFT) key = 'A';
      else if(code == AKEYCODE_DPAD_RIGHT) key = 'D';
      else if(code == AKEYCODE_ENTER) key = 13;
      if(key && key < 512){
        if(act == AKEY_EVENT_ACTION_DOWN){ in.down[key] = true; in.pressed[key] = true; }
        else if(act == AKEY_EVENT_ACTION_UP) in.down[key] = false;
        return 1;
      }
    }
    return 0;
  }

  void beginFrame() override {
    in.newFrame();
    pumpEvents();
    // A new window means the old surface is dead. Rebuild it before anything draws, and if the window
    // is not there yet, wait for it - drawing into no surface is exactly how a phone shows a black
    // screen while the log says the game is running.
    if(surf == EGL_NO_SURFACE || app->window != surfWin){
      int waited = 0;
      while(!closeRequested && !app->destroyRequested){
        if(createSurface()){
          surfaceRebuilds++;
          logLine("surface rebuilt on the current window (%dx%d), rebuild %d", width, height, surfaceRebuilds);
          firstFrameSizeLogged = false;
          break;
        }
        usleep(30000);
        pumpEvents();
        if(++waited == 200) logLine("still no window after 6s");
      }
    }
    // the surface can change size under us - the launcher settles into landscape after the window is
    // created - and the game lays its whole UI out from width/height every frame
    if(surf != EGL_NO_SURFACE){
      EGLint sw = 0, sh = 0;
      if(eglQuerySurface(dpy, surf, EGL_WIDTH, &sw) == EGL_TRUE && eglQuerySurface(dpy, surf, EGL_HEIGHT, &sh) == EGL_TRUE){
        if(sw > 0 && sh > 0 && (sw != width || sh != height)){
          width = sw; height = sh;
          logLine("surface resized to %dx%d", width, height);
        }
        if(!firstFrameSizeLogged){
          firstFrameSizeLogged = true;
          logLine("first frame surface %dx%d", width, height);
        }
      }
    }
    struct timeval tv; gettimeofday(&tv, nullptr);
    double now = (double)tv.tv_sec + (double)tv.tv_usec * 1e-6;
    dt = now - lastT;
    if(dt < 0.0) dt = 0.0;
    if(dt > 0.1) dt = 0.1;
    lastT = now;
  }

  void endFrame() override {
    if(surf == EGL_NO_SURFACE) return;
    // one readback, three frames in: this says whether the frame has any content in it at all, which is
    // the difference between "the game drew black" and "the game drew and nothing reached the screen".
    if(++framesSwapped == 3){
      unsigned char px[4] = {0, 0, 0, 0};
      glPixelStorei(GL_PACK_ALIGNMENT, 1);
      glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
      logLine("frame 3 centre pixel %d,%d,%d,%d, gl error 0x%x", px[0], px[1], px[2], px[3], (unsigned)glGetError());
    }
    if(eglSwapBuffers(dpy, surf)){
      if(swapFails){ logLine("swap ok again after %d failures", swapFails); swapFails = 0; }
      return;
    }
    const EGLint e = eglGetError();
    swapFails++;
    if(swapFails <= 3 || (swapFails % 120) == 0) logLine("swap failed %d times, egl error 0x%x", swapFails, (unsigned)e);
    if(swapFails == 3){
      logLine("rebuilding the surface after repeated swap failures");
      if(createSurface()) surfaceRebuilds++;
    }
  }
  bool alive() override { return !closeRequested && !app->destroyRequested; }

  void screenshot(const char* path) override {
    std::vector<unsigned char> px((size_t)width * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* f = fopen(path, "wb");
    if(!f) return;
    fprintf(f, "P6\n%d %d\n255\n", width, height);
    for(int y = height - 1; y >= 0; y--)
      for(int x = 0; x < width; x++) fwrite(&px[((size_t)y * width + x) * 4], 1, 3, f);
    fclose(f);
  }

  // The phone has no keyboard for the JOIN field, so the address comes off the clipboard. Java owns
  // the clipboard API. Two rules here, both learned the hard way: never use FindClass on this thread
  // (it can fail and leave a pending exception, and a pending exception kills the process on the next
  // JNI call), and always clear anything the JVM raised before returning to the game.
  bool clipboardText(char* out, int cap) override {
    if(out && cap > 0) out[0] = 0;
    if(!g_vm || !out || cap <= 0) return false;
    if(!app || !app->activity || !app->activity->clazz){ logLine("clipboard: no activity object"); return false; }
    logLine("clipboard: asking java");
    JNIEnv* env = nullptr;
    bool attached = false;
    if(g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK){
      if(g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK){ logLine("clipboard: could not attach"); return false; }
      attached = true;
    }
    bool got = false;
    jclass cls = env->GetObjectClass(app->activity->clazz);   // the running activity's own class
    if(cls){
      jmethodID mid = env->GetStaticMethodID(cls, "clipboard", "()Ljava/lang/String;");
      if(!mid && env->ExceptionCheck()) env->ExceptionClear();
      if(mid){
        jstring js = (jstring)env->CallStaticObjectMethod(cls, mid);
        if(env->ExceptionCheck()){
          env->ExceptionClear();
          logLine("clipboard: java raised an exception");
        } else if(js){
          const char* c = env->GetStringUTFChars(js, nullptr);
          if(c){
            snprintf(out, (size_t)cap, "%s", c);
            env->ReleaseStringUTFChars(js, c);
            got = out[0] != 0;
          } else if(env->ExceptionCheck()) env->ExceptionClear();
          env->DeleteLocalRef(js);
        }
      }
      env->DeleteLocalRef(cls);
    }
    if(env->ExceptionCheck()) env->ExceptionClear();
    if(attached) g_vm->DetachCurrentThread();
    logLine("clipboard: %s", got ? "read ok" : "nothing to read");
    return got;
  }

  const char* assetRoot() override { return root.c_str(); }
};

AndroidPlatform* g_platform = nullptr;

int32_t onInputEventThunk(android_app* app, AInputEvent* e){
  (void)app;
  return g_platform ? g_platform->onInput(e) : 0;
}

void onAppCmd(android_app* app, int32_t cmd){
  switch(cmd){
    case APP_CMD_INIT_WINDOW:
      if(g_platform) g_platform->windowReady = true;
      logLine("cmd: window init");
      break;
    case APP_CMD_TERM_WINDOW:
      if(g_platform) g_platform->windowReady = false;
      logLine("cmd: window gone");
      break;
    case APP_CMD_WINDOW_RESIZED:
      logLine("cmd: window resized");
      break;
    case APP_CMD_CONFIG_CHANGED:
      logLine("cmd: config changed");
      break;
    case APP_CMD_GAINED_FOCUS:
      logLine("cmd: focus in");
      break;
    case APP_CMD_LOST_FOCUS:
      logLine("cmd: focus out");
      break;
    case APP_CMD_DESTROY:
      if(g_platform) g_platform->closeRequested = true;
      break;
    default: break;
  }
  (void)app;
}

}  // namespace

// Breadcrumbs from the game itself. A segfault tells us nothing; the last breadcrumb tells us where.
void mazeGameLog(const char* fmt, ...){
  char b[512];
  va_list ap; va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  logLine("%s", b);
}

extern "C" void mazeAndroidLog(const char* msg){
  logLine("crumb: %s", msg ? msg : "");
}

int gameRun(Platform* p, int argc, char** argv);

void android_main(struct android_app* app){
  AndroidPlatform plat;
  g_platform = &plat;
  plat.app = app;
  g_vm = app->activity->vm;
  app->onAppCmd = onAppCmd;
  app->onInputEvent = onInputEventThunk;

  // the log sits next to the app's data; he can send this file
  // externalDataPath is Android/data/<package>/files, which a file manager can reach without root
  const char* base = app->activity->externalDataPath ? app->activity->externalDataPath
                                                     : app->activity->internalDataPath;
  std::string logPath = std::string(base) + "/mazebound-log.txt";
  g_logPath = logPath;
  g_logFd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  struct stat st;
  if(g_logFd >= 0 && stat(logPath.c_str(), &st) == 0 && st.st_size > 262144){
    close(g_logFd);
    g_logFd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  }
  signal(SIGSEGV, crashHandler);
  signal(SIGABRT, crashHandler);
  signal(SIGFPE, crashHandler);
  signal(SIGBUS, crashHandler);
  logLine("MAZEBOUND mobile " MAZE_MOBILE_VERSION " native start");

  // wait for the window before touching EGL
  while(!app->window){
    int events;
    struct android_poll_source* source;
    if(ALooper_pollOnce(-1, nullptr, &events, (void**)&source) >= 0 && source) source->process(app, source);
    if(app->destroyRequested){ logLine("destroyed before the window existed"); return; }
  }

  if(!plat.init(1280, 720, "MAZEBOUND")){
    javaFatal("no graphics surface: EGL could not give the game a display, config, surface or context");
    return;                       // no surface to draw an error page on
  }
  logLine("surface %dx%d", plat.width, plat.height);

  // A missing game file must never turn into a crash further down. If the assets did not land, say so
  // on screen and in the log, and stop here.
  {
    std::string assetsDir = std::string(app->activity->internalDataPath) + "/assets";
    struct stat st2;
    bool ok = stat((assetsDir + "/models/key.obj").c_str(), &st2) == 0 &&
              stat((assetsDir + "/textures/floor.jpg").c_str(), &st2) == 0;
    logLine("assets check: key.obj %s, floor.jpg %s",
            stat((assetsDir + "/models/key.obj").c_str(), &st2) == 0 ? "present" : "MISSING",
            stat((assetsDir + "/textures/floor.jpg").c_str(), &st2) == 0 ? "present" : "MISSING");
    if(!ok){
      javaFatal("the game files could not be unpacked from the APK, so the game cannot start. Log: mazebound-log.txt");
      logLine("FATAL: assets missing, not starting the game");
      ErrorScreen es; es.init();
      for(;;){
        es.draw(plat.width, plat.height, "MAZEBOUND ERROR 004", "GAME FILES MISSING", "SEE MAZEBOUND-LOG.TXT");
        eglSwapBuffers(plat.dpy, plat.surf);
        int events; struct android_poll_source* src;
        ALooper_pollOnce(120, nullptr, &events, (void**)&src);
        if(src) src->process(app, src);
        if(app->destroyRequested) return;
      }
    }
  }

  if(!gladLoadGLUserPtr((GLADuserptrloadfunc)([](void* up, const char* n) -> GLADapiproc {
        Platform* pl = (Platform*)up;
        return (GLADapiproc)pl->glProc(n);
      }), &plat)){
    javaFatal("the OpenGL ES entry points could not be loaded on this device");
    logLine("FATAL: GL entry points could not be loaded");
    ErrorScreen es; es.init();
    for(;;){
      es.draw(plat.width, plat.height, "MAZEBOUND ERROR 002", "GLES2 COULD NOT LOAD", "SEE MAZEBOUND-LOG.TXT");
      eglSwapBuffers(plat.dpy, plat.surf);
      int events; struct android_poll_source* src;
      ALooper_pollOnce(120, nullptr, &events, (void**)&src);
      if(src) src->process(app, src);
      if(app->destroyRequested) return;
    }
  }
  // glad loads only the GL version it parsed from the version string. "OpenGL ES 2.0" means it skips
  // everything from GL 3.0 up, and the framebuffer objects sit in that range even though ES 2.0 has
  // them. Fill those slots before anything asks for them.
  {
    char missing[512];
    int filled = mazeGLES2FillMissing(missing, sizeof missing);
    logLine("entry points filled from the driver: %d, still missing: %s", filled, missing[0] ? missing : "none");
  }

  // Every entry point the game actually calls has to be non-null. A null one is a segfault with no
  // message, so it is checked here where the log can still say which call is missing.
  {
    int missing = 0;
#define NEED(fn) if(!glad_##fn){ logLine("MISSING ENTRY POINT %s", #fn); missing++; }
    NEED(glCreateShader) NEED(glShaderSource) NEED(glCompileShader) NEED(glCreateProgram)
    NEED(glAttachShader) NEED(glLinkProgram) NEED(glUseProgram) NEED(glGetUniformLocation)
    NEED(glUniform1i) NEED(glUniform1f) NEED(glUniform2f) NEED(glUniform3f) NEED(glUniform4f)
    NEED(glUniformMatrix4fv) NEED(glGenBuffers) NEED(glBindBuffer) NEED(glBufferData)
    NEED(glBufferSubData) NEED(glGenVertexArrays) NEED(glBindVertexArray) NEED(glVertexAttribPointer)
    NEED(glEnableVertexAttribArray) NEED(glDisableVertexAttribArray) NEED(glDrawArrays)
    NEED(glDrawElements) NEED(glGenTextures) NEED(glBindTexture) NEED(glTexImage2D)
    NEED(glTexParameteri) NEED(glActiveTexture) NEED(glGenFramebuffers) NEED(glBindFramebuffer)
    NEED(glFramebufferTexture2D) NEED(glGenRenderbuffers) NEED(glBindRenderbuffer)
    NEED(glRenderbufferStorage) NEED(glFramebufferRenderbuffer) NEED(glCheckFramebufferStatus)
    NEED(glClear) NEED(glClearColor) NEED(glViewport) NEED(glEnable) NEED(glDisable)
    NEED(glDepthFunc) NEED(glBlendFunc) NEED(glBlendFuncSeparate) NEED(glCullFace) NEED(glGetError)
    NEED(glGenerateMipmap) NEED(glScissor) NEED(glPixelStorei) NEED(glReadPixels) NEED(glDepthMask)
    NEED(glDeleteTextures) NEED(glDeleteBuffers) NEED(glDeleteProgram) NEED(glDeleteShader)
    NEED(glGetShaderiv) NEED(glGetProgramiv) NEED(glGetShaderInfoLog) NEED(glGetProgramInfoLog)
    NEED(glGetAttachedShaders) NEED(glGetIntegerv) NEED(glGetString) NEED(glUniformMatrix3fv)
    NEED(glUniform3fv) NEED(glUniform2fv) NEED(glDrawElements) NEED(glDisableVertexAttribArray)
#undef NEED
    logLine("entry point check: %d missing", missing);
    if(missing > 0){
      javaFatal("this device's OpenGL ES driver is missing functions the game needs. Log: mazebound-log.txt");
      logLine("FATAL: GL entry points missing");
      ErrorScreen es; es.init();
      for(;;){
        es.draw(plat.width, plat.height, "MAZEBOUND ERROR 002", "GLES2 INCOMPLETE", "SEE MAZEBOUND-LOG.TXT");
        eglSwapBuffers(plat.dpy, plat.surf);
        int events; struct android_poll_source* src;
        ALooper_pollOnce(120, nullptr, &events, (void**)&src);
        if(src) src->process(app, src);
        if(app->destroyRequested) return;
      }
    }
  }
  logLine("GL %s | %s", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
  {
    // the skinned hunter draws with 32-bit indices, which ES 2.0 only allows as an extension
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    logLine("OES_element_index_uint %s", (ext && strstr(ext, "GL_OES_element_index_uint")) ? "present" : "MISSING");
  }
  logLine("RUNNING");
  int rc = gameRun(&plat, 0, nullptr);
  logLine("EXIT %d", rc);
  if(rc != 0){
    char msg[128];
    snprintf(msg, sizeof msg, "the game stopped with error code %d", rc);
    javaFatal(msg);
  }
  if(rc != 0){
    ErrorScreen es; es.init();
    for(;;){
      es.draw(plat.width, plat.height, "MAZEBOUND ERROR 003", "THE GAME STOPPED WITH AN ERROR", "SEE MAZEBOUND-LOG.TXT");
      eglSwapBuffers(plat.dpy, plat.surf);
      int events; struct android_poll_source* src;
      ALooper_pollOnce(120, nullptr, &events, (void**)&src);
      if(src) src->process(app, src);
      if(app->destroyRequested) return;
    }
  }
}
