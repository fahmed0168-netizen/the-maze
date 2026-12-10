// See gles2_gl.h. This file patches glad's function pointers after the ES 2.0 context is current, so
// every call site in game.cpp keeps working as it does on desktop.
#include <glad/gl.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>
#include <utility>
#include <vector>
#include "gles2_gl.h"

// ---------------------------------------------------------------- shader dialect
static std::string toES100(const char* src, GLenum type, std::vector<std::pair<std::string,int> >& binds){
  std::string s(src ? src : "");
  bool vert = (type == GL_VERTEX_SHADER);
  size_t v = s.find("#version");
  if(v != std::string::npos){
    size_t e = s.find('\n', v);
    s = "#version 100\n" + (e == std::string::npos ? std::string() : s.substr(e + 1));
  }
  // layout(location = N) is not in ES 1.00. Remember the name and the slot, drop the qualifier, and
  // bind it by name at link time so the phone build feeds each attribute the slot the game expects.
  for(;;){
    size_t p = s.find("layout(location");
    if(p == std::string::npos) break;
    size_t eq = s.find('=', p);
    size_t close = s.find(')', p);
    if(eq == std::string::npos || close == std::string::npos) break;
    int loc = std::atoi(s.c_str() + eq + 1);
    size_t semi = s.find(';', close);
    if(semi != std::string::npos){
      std::string decl = s.substr(close + 1, semi - close - 1);   // " in vec3 aPos"
      size_t e = decl.find_last_not_of(" \t");
      size_t b = decl.find_last_of(" \t", e);
      if(e != std::string::npos && b != std::string::npos){
        std::string name = decl.substr(b + 1, e - b);
        if(!name.empty()) binds.push_back(std::make_pair(name, loc));
      }
    }
    s.erase(p, close - p + 1);
  }
  if(!vert){
    size_t p;
    while((p = s.find("out vec4 FragColor;")) != std::string::npos) s.erase(p, 19);
    // advance past each replacement, or the inserted text matches again and the loop never ends
    for(size_t q = 0; (q = s.find("FragColor", q)) != std::string::npos; ){
      bool already = q >= 3 && s.compare(q - 3, 3, "gl_") == 0;   // shaders written for ES 1.00 already
      if(already){ q += 9; continue; }
      s.replace(q, 9, "gl_FragColor");
      q += 12;
    }
    for(size_t q = 0; (q = s.find("texture(", q)) != std::string::npos; q += 10)
      s.replace(q, 8, "texture2D(");
  }
  // in/out become attribute/varying; the word boundaries keep "int", "min" and friends intact
  const char* from = "out";
  const char* to = "varying";
  for(;;){
    size_t p = 0;
    bool found = false;
    while((p = s.find(from, p)) != std::string::npos){
      bool lb = p == 0 || !(isalnum((unsigned char)s[p-1]) || s[p-1] == '_');
      size_t a = p + strlen(from);
      bool rb = a >= s.size() || !(isalnum((unsigned char)s[a]) || s[a] == '_');
      if(lb && rb){ s.replace(p, strlen(from), to); found = true; break; }
      p = a;
    }
    if(!found) break;
  }
  from = "in"; to = vert ? "attribute" : "varying";
  for(;;){
    size_t p = 0;
    bool found = false;
    while((p = s.find(from, p)) != std::string::npos){
      bool lb = p == 0 || !(isalnum((unsigned char)s[p-1]) || s[p-1] == '_');
      size_t a = p + strlen(from);
      bool rb = a >= s.size() || !(isalnum((unsigned char)s[a]) || s[a] == '_');
      if(lb && rb){ s.replace(p, strlen(from), to); found = true; break; }
      p = a;
    }
    if(!found) break;
  }
  if(!vert){
    size_t nl = s.find('\n');
    s.insert(nl == std::string::npos ? s.size() : nl + 1,
             "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n");
  }
  return s;
}

static GLuint shimCreateShader(GLenum t);
static void shimShaderSource(GLuint, GLsizei, const GLchar* const*, const GLint*);
static void shimGenVertexArrays(GLsizei, GLuint*);
static void shimBindVertexArray(GLuint);
static void shimDeleteVertexArrays(GLsizei, const GLuint*);
static void shimVertexAttribPointer(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
static void shimBindBuffer(GLenum, GLuint);
static void shimTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
static void shimRbStorage(GLenum, GLenum, GLsizei, GLsizei);
static void shimRbStorageMs(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static void shimBlit(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void shimReadBuffer(GLenum);

// ---------------------------------------------------------------- VAO emulation
// ES 2.0 has no vertex array objects. Each VAO the game creates gets a table of the attribute state
// that was set while it was bound, and binding it again re-applies that state.
struct Attrib { GLuint buf; GLint size; GLenum type; GLboolean norm; GLsizei stride; const void* ptr; };
struct VaoRec { std::vector<Attrib> attribs; GLuint elementBuf; GLuint realVao; VaoRec() : elementBuf(0), realVao(0) {} };
static PFNGLVERTEXATTRIBPOINTERPROC realVertexAttribPointer = nullptr;
static PFNGLENABLEVERTEXATTRIBARRAYPROC realEnableVertexAttribArray = nullptr;
static PFNGLDISABLEVERTEXATTRIBARRAYPROC realDisableVertexAttribArray = nullptr;
static PFNGLBINDBUFFERPROC realBindBuffer = nullptr;
static PFNGLSHADERSOURCEPROC realShaderSource = nullptr;
static PFNGLCREATESHADERPROC realCreateShader = nullptr;
static PFNGLGENVERTEXARRAYSPROC realGenVertexArrays = nullptr;
static PFNGLBINDVERTEXARRAYPROC realBindVertexArray = nullptr;
static PFNGLDRAWARRAYSPROC realDrawArrays = nullptr;
static PFNGLDRAWELEMENTSPROC realDrawElements = nullptr;
static int g_drawCount = 0;
static GLuint currentVao();
static void shimDrawArrays(GLenum mode, GLint first, GLsizei count){
  if(realDrawArrays) realDrawArrays(mode, first, count);
  if(getenv("MAZE_GLES2_TRACE") && g_drawCount < 40){
    GLint prog = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    fprintf(stderr, "gles2: drawArrays mode=0x%x first=%d count=%d prog=%d vao=%u err=0x%x\n",
            (unsigned)mode, (int)first, (int)count, (int)prog, currentVao(), (unsigned)glGetError());
    g_drawCount++;
  }
}
static void shimDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices){
  if(realDrawElements) realDrawElements(mode, count, type, indices);
  if(getenv("MAZE_GLES2_TRACE") && g_drawCount < 40){
    GLint prog = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    fprintf(stderr, "gles2: drawElements mode=0x%x count=%d prog=%d vao=%u err=0x%x\n",
            (unsigned)mode, (int)count, (int)prog, currentVao(), (unsigned)glGetError());
    g_drawCount++;
  }
}
static GLuint g_defaultRealVao = 0;   // ES 3.x refuses draws and element-buffer binds with VAO 0 bound
static PFNGLTEXIMAGE2DPROC realTexImage2D = nullptr;
static PFNGLRENDERBUFFERSTORAGEPROC realRbStorage = nullptr;
static std::map<GLuint, std::vector<std::pair<std::string,int> > > g_binds;   // shader -> layout slots
static std::vector<VaoRec> g_vaos;
static GLuint g_boundVao = 0;
static GLuint currentVao(){ return g_boundVao; }
static GLuint g_curElementBuf = 0;
static void applyVao(GLuint vao){
  if(vao == 0 || vao >= g_vaos.size()) return;
  if(getenv("MAZE_GLES2_TRACE")) fprintf(stderr, "gles2: applyVao %u (%zu attribs)\n", vao, g_vaos[vao].attribs.size());
  VaoRec& r = g_vaos[vao];
  for(size_t i = 0; i < r.attribs.size(); i++){
    const Attrib& a = r.attribs[i];
    if(!a.ptr && !a.buf) continue;
    realBindBuffer(GL_ARRAY_BUFFER, a.buf);
    realVertexAttribPointer((GLuint)i, a.size, a.type, a.norm, a.stride, a.ptr);
    realEnableVertexAttribArray((GLuint)i);
  }
  if(r.elementBuf) realBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r.elementBuf);
}

static void shimGenVertexArrays(GLsizei n, GLuint* arrays){
  // id 0 means "no vertex array object" everywhere in the game, so the first emulated id is 1
  if(g_vaos.empty()) g_vaos.push_back(VaoRec());
  for(GLsizei i = 0; i < n; i++){
    g_vaos.push_back(VaoRec());
    arrays[i] = (GLuint)(g_vaos.size() - 1);
    // a real ES 3.x driver refuses to draw with vertex array object 0 bound, so keep a real one per
    // emulated one where the driver has them; on a real ES 2.0 phone there are none and 0 is correct
    if(realGenVertexArrays) realGenVertexArrays(1, &g_vaos[arrays[i]].realVao);
  }
}
static void shimBindVertexArray(GLuint vao){
  if(getenv("MAZE_GLES2_TRACE")) fprintf(stderr, "gles2: bindVao %u\n", vao);
  g_boundVao = vao;
  if(realBindVertexArray){
    if(vao && vao < g_vaos.size()) realBindVertexArray(g_vaos[vao].realVao);
    else {
      if(!g_defaultRealVao && realGenVertexArrays) realGenVertexArrays(1, &g_defaultRealVao);
      realBindVertexArray(g_defaultRealVao);
    }
  }
  applyVao(vao);
}
static void shimDeleteVertexArrays(GLsizei n, const GLuint* arrays){
  for(GLsizei i = 0; i < n; i++)
    if(arrays[i] < g_vaos.size()) g_vaos[arrays[i]] = VaoRec();
}
static void shimVertexAttribPointer(GLuint idx, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void* ptr){
  if(!realVertexAttribPointer) return;
  if(getenv("MAZE_GLES2_TRACE")){
    GLint bb = -1; glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &bb);
    fprintf(stderr, "gles2: attribPointer idx=%u buf=%d vao=%u\n", idx, (int)bb, g_boundVao);
  }
  if(g_boundVao && g_boundVao < g_vaos.size()){
    VaoRec& r = g_vaos[g_boundVao];
    if(r.attribs.size() <= idx) r.attribs.resize(idx + 1);
    GLint buf = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buf);
    r.attribs[idx].buf = (GLuint)buf;
    r.attribs[idx].size = size; r.attribs[idx].type = type; r.attribs[idx].norm = norm;
    r.attribs[idx].stride = stride; r.attribs[idx].ptr = ptr;
  }
  realVertexAttribPointer(idx, size, type, norm, stride, ptr);
}
static void shimBindBuffer(GLenum target, GLuint buf){
  if(!realBindBuffer) return;
  if(getenv("MAZE_GLES2_TRACE")) fprintf(stderr, "gles2: bindBuffer 0x%x %u\n", (unsigned)target, buf);
  if(target == GL_ELEMENT_ARRAY_BUFFER && g_boundVao && g_boundVao < g_vaos.size())
    g_vaos[g_boundVao].elementBuf = buf;
  realBindBuffer(target, buf);
}

// ---------------------------------------------------------------- format and call mapping
static void shimShaderSource(GLuint shader, GLsizei count, const GLchar* const* str, const GLint* len){
  if(!realShaderSource){ return; }
  if(count != 1 || !str || !str[0]){ realShaderSource(shader, count, str, len); return; }
  GLint type = 0;
  glGetShaderiv(shader, GL_SHADER_TYPE, &type);
  std::vector<std::pair<std::string,int> > binds;
  std::string out = toES100(str[0], (GLenum)type, binds);
  g_binds[shader] = binds;
  const char* p = out.c_str();
  GLint n = (GLint)out.size();
  if(getenv("MAZE_GLES2_DUMP")) fprintf(stderr, "---- translated shader (%s) ----\n%s\n", type == GL_VERTEX_SHADER ? "vs" : "fs", p);
  realShaderSource(shader, 1, &p, &n);
}
static void shimTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLint border,
                           GLenum format, GLenum type, const void* data){
  if(!realTexImage2D) return;
  if(getenv("MAZE_GLES2_TRACE")) fprintf(stderr, "gles2: texImage2D internal=0x%x %dx%d fmt=0x%x\n", (unsigned)internalformat, (int)w, (int)h, (unsigned)format);
  if(internalformat == GL_RGBA8) internalformat = GL_RGBA;
  else if(internalformat == GL_RGB8) internalformat = GL_RGB;
  else if(internalformat == GL_R8){
    // single-channel textures (the font atlas) do not exist in ES 2.0. LUMINANCE is the stand-in, and
    // the pixel format has to move with it: internal LUMINANCE with format RED is rejected outright,
    // which left the glyph texture incomplete and every letter black.
    internalformat = 0x1909;                       // GL_LUMINANCE
    if(format == 0x1903) format = 0x1909;          // GL_RED -> GL_LUMINANCE
  }
  realTexImage2D(target, level, internalformat, w, h, border, format, type, data);
}
static void shimRbStorage(GLenum target, GLenum fmt, GLsizei w, GLsizei h){
  if(!realRbStorage) return;
  if(fmt == GL_DEPTH24_STENCIL8) fmt = 0x88F0;   // GL_DEPTH24_STENCIL8_OES
  realRbStorage(target, fmt, w, h);
}
static void shimRbStorageMs(GLenum target, GLsizei samples, GLenum fmt, GLsizei w, GLsizei h){
  (void)samples;
  shimRbStorage(target, fmt, w, h);
}
static void shimBlit(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum){ /* no MSAA path on ES 2.0 */ }
static void shimReadBuffer(GLenum){}

// ---------------------------------------------------------------- filling what glad skips
// glad only loads the GL version it parsed out of glGetString(GL_VERSION). A phone says
// "OpenGL ES 2.0", so every 3.0-and-up slot stays null - and the framebuffer objects live in that
// range even though they are core in ES 2.0. Those slots are filled here from the driver, with the
// ES 2.0 shims taking the calls ES 2.0 genuinely does not have (VAO, blit, multisample storage).
#define X(fn) { #fn, (void**)&glad_##fn },
static const struct { const char* name; void** slot; } kGL3[] = {
#include "gles2_gl3_list.h"
};
#undef X

static void* g_glLib = nullptr;
typedef void* (*EglGetProcFn)(const char*);
static EglGetProcFn g_eglGetProc = nullptr;
void* mazeGLES2DriverSym(const char* name){
  if(!name) return nullptr;
  if(!g_glLib) g_glLib = dlopen("libGLESv2.so", RTLD_NOW | RTLD_GLOBAL);
  void* p = g_glLib ? dlsym(g_glLib, name) : nullptr;
  if(!p){
    // eglGetProcAddress is the route for extensions; looked up through dlsym so this file needs no EGL header
    if(!g_eglGetProc) g_eglGetProc = (EglGetProcFn)dlsym(RTLD_DEFAULT, "eglGetProcAddress");
    if(g_eglGetProc) p = g_eglGetProc(name);
  }
  if(!p) p = dlsym(RTLD_DEFAULT, name);
  return p;
}

int mazeGLES2FillMissing(char* missingOut, unsigned long cap){
  if(missingOut && cap) missingOut[0] = 0;
  unsigned long used = 0;
  int filled = 0;
  for(size_t i = 0; i < sizeof(kGL3) / sizeof(kGL3[0]); i++){
    const char* n = kGL3[i].name;
    void** slot = kGL3[i].slot;
    if(!slot || *slot) continue;
    void* p = (void*)mazeGLES2Resolve(n, (GLADapiproc)mazeGLES2DriverSym(n));
    if(p){ *slot = p; filled++; continue; }
    if(missingOut && used + strlen(n) + 2 < cap){
      if(used) missingOut[used++] = ' ';
      size_t l = strlen(n);
      memcpy(missingOut + used, n, l);
      used += l;
      missingOut[used] = 0;
    }
  }
  return filled;
}

void mazeGLES2SelfCheck(){
  fprintf(stderr, "gles2: selfcheck shimShaderSource=%p glad=%p shimCreate=%p gladCreate=%p\n",
          (void*)shimShaderSource, (void*)glad_glShaderSource, (void*)shimCreateShader, (void*)glad_glCreateShader);
}
static PFNGLLINKPROGRAMPROC realLinkProgram = nullptr;
static PFNGLBINDATTRIBLOCATIONPROC realBindAttribLocation = nullptr;
static void shimLinkProgram(GLuint p){
  if(!realLinkProgram) return;
  // what layout(location=N) did on desktop: the phone dialect has to be told by name
  if(realBindAttribLocation){
    GLuint sh[8]; GLsizei n = 0;
    glGetAttachedShaders(p, 8, &n, sh);
    for(GLsizei i = 0; i < n; i++){
      std::map<GLuint, std::vector<std::pair<std::string,int> > >::iterator it = g_binds.find(sh[i]);
      if(it == g_binds.end()) continue;
      for(size_t k = 0; k < it->second.size(); k++)
        realBindAttribLocation(p, it->second[k].second, it->second[k].first.c_str());
    }
  }
  realLinkProgram(p);
  if(getenv("MAZE_GLES2_TRACE")){
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if(!ok){
      char log[1024]; GLsizei n = 0; glGetProgramInfoLog(p, sizeof log, &n, log);
      fprintf(stderr, "gles2: LINK FAILED program %u: %s\n", p, log);
      GLuint sh[8]; GLsizei ns = 0; glGetAttachedShaders(p, 8, &ns, sh);
      for(GLsizei i = 0; i < ns; i++){
        GLint c = 0; glGetShaderiv(sh[i], GL_COMPILE_STATUS, &c);
        if(!c){ char sl[1024]; GLsizei m = 0; glGetShaderInfoLog(sh[i], sizeof sl, &m, sl);
          fprintf(stderr, "gles2: COMPILE FAILED shader %u: %s\n", sh[i], sl); }
      }
    } else fprintf(stderr, "gles2: link ok program %u\n", p);
  }
}
static GLuint shimCreateShader(GLenum t){ if(!realCreateShader) return 0; GLuint r = realCreateShader(t); fprintf(stderr, "gles2: createShader type=0x%x -> %u\n", (unsigned)t, r); return r; }

GLADapiproc mazeGLES2Resolve(const char* name, GLADapiproc real){
  static bool init = false;
  if(!init){
    realVertexAttribPointer = glad_glVertexAttribPointer;
    realEnableVertexAttribArray = glad_glEnableVertexAttribArray;
    realDisableVertexAttribArray = glad_glDisableVertexAttribArray;
    realBindBuffer = glad_glBindBuffer;
    realShaderSource = glad_glShaderSource;
    realTexImage2D = glad_glTexImage2D;
    realRbStorage = glad_glRenderbufferStorage;
    init = true;
    fprintf(stderr, "gles2: ES 2.0 shims ready (shader dialect, VAO emulation, formats, no MSAA)\n");
  }
  if(!name) return real;
  if(!strcmp(name, "glShaderSource")){ realShaderSource = (PFNGLSHADERSOURCEPROC)real; fprintf(stderr, "gles2: resolve glShaderSource -> shim\n"); return (GLADapiproc)shimShaderSource; }
  if(!strcmp(name, "glCreateShader")){ realCreateShader = (PFNGLCREATESHADERPROC)real; return (GLADapiproc)shimCreateShader; }
  if(!strcmp(name, "glLinkProgram")){ realLinkProgram = (PFNGLLINKPROGRAMPROC)real; return (GLADapiproc)shimLinkProgram; }
  if(!strcmp(name, "glBindAttribLocation")){ realBindAttribLocation = (PFNGLBINDATTRIBLOCATIONPROC)real; return real; }
  if(!strcmp(name, "glGenVertexArrays")){ realGenVertexArrays = (PFNGLGENVERTEXARRAYSPROC)real; return (GLADapiproc)shimGenVertexArrays; }
  if(!strcmp(name, "glDrawArrays")){ realDrawArrays = (PFNGLDRAWARRAYSPROC)real; return (GLADapiproc)shimDrawArrays; }
  if(!strcmp(name, "glDrawElements")){ realDrawElements = (PFNGLDRAWELEMENTSPROC)real; return (GLADapiproc)shimDrawElements; }
  if(!strcmp(name, "glBindVertexArray")){ realBindVertexArray = (PFNGLBINDVERTEXARRAYPROC)real; return (GLADapiproc)shimBindVertexArray; }
  if(!strcmp(name, "glDeleteVertexArrays")) return (GLADapiproc)shimDeleteVertexArrays;
  if(!strcmp(name, "glVertexAttribPointer")){ realVertexAttribPointer = (PFNGLVERTEXATTRIBPOINTERPROC)real; return (GLADapiproc)shimVertexAttribPointer; }
  if(!strcmp(name, "glBindBuffer")){ realBindBuffer = (PFNGLBINDBUFFERPROC)real; return (GLADapiproc)shimBindBuffer; }
  if(!strcmp(name, "glEnableVertexAttribArray")){ realEnableVertexAttribArray = (PFNGLENABLEVERTEXATTRIBARRAYPROC)real; return real; }
  if(!strcmp(name, "glDisableVertexAttribArray")){ realDisableVertexAttribArray = (PFNGLDISABLEVERTEXATTRIBARRAYPROC)real; return real; }
  if(!strcmp(name, "glTexImage2D")){ realTexImage2D = (PFNGLTEXIMAGE2DPROC)real; return (GLADapiproc)shimTexImage2D; }
  if(!strcmp(name, "glRenderbufferStorage")){ realRbStorage = (PFNGLRENDERBUFFERSTORAGEPROC)real; return (GLADapiproc)shimRbStorage; }
  if(!strcmp(name, "glRenderbufferStorageMultisample")) return (GLADapiproc)shimRbStorageMs;
  if(!strcmp(name, "glBlitFramebuffer")) return (GLADapiproc)shimBlit;
  if(!strcmp(name, "glReadBuffer")) return (GLADapiproc)shimReadBuffer;
  return real;
}
