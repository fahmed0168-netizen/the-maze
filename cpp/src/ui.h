#pragma once
#include <glad/gl.h>
#include <vector>
#include <cstring>
#include <cstdio>
#include <cmath>
#include "stb_easy_font.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

static GLuint uiCompile(GLenum type, const char* src){
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if(!ok){ char log[2048]; GLsizei n = 0; glGetShaderInfoLog(s, sizeof log, &n, log); fprintf(stderr, "shader: %.*s\n", (int)n, log); return 0; }
  return s;
}
static GLuint uiLink(const char* vs, const char* fs){
  GLuint v = uiCompile(GL_VERTEX_SHADER, vs), f = uiCompile(GL_FRAGMENT_SHADER, fs);
  if(!v || !f) return 0;
  GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
  GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if(!ok){ char log[2048]; GLsizei n = 0; glGetProgramInfoLog(p, sizeof log, &n, log); fprintf(stderr, "link: %.*s\n", (int)n, log); return 0; }
  glDeleteShader(v); glDeleteShader(f);
  return p;
}

struct UiVert { float x, y, r, g, b, a; };
struct UiTVert { float x, y, u, v, r, g, b, a; };

// one rasterised size of the UI font, packed into a single-channel atlas
struct UiFace {
  GLuint tex = 0;
  int px = 0, aw = 0, ah = 0;
  float ascent = 0.0f, descent = 0.0f, lineGap = 0.0f;
  float pxExact = 0.0f;              // the size the glyphs were rasterised at, before rounding
  bool ok = false;
  stbtt_packedchar ch[95] = {};
  float adv[95] = {};
};

/* Immediate-mode 2D layer for the HUD and the menus: solid quads, soft discs, and
   text from a real TrueType face (anti-aliased) instead of the blocky 5x7 bitmap font. */
struct UiBatch {
  std::vector<UiVert> v;
  enum { kFaceN = 20 };
  std::vector<UiTVert> tvf[kFaceN];
  GLuint vao = 0, vbo = 0, prog = 0;
  GLint uRes = -1;
  // textured (text) pass
  GLuint tvao = 0, tvbo = 0, tprog = 0;
  GLint tuRes = -1, tuTex = -1;
  // one rasterised face per text size actually used, packed the first time that size is drawn, so
  // every glyph is drawn at the size it was rasterised at. A single 22 px face squeezed down to
  // 9 px is what read as blocky.
  struct FaceSlot { UiFace f; float px = 0.0f; unsigned long long used = 0; };
  FaceSlot faces_[kFaceN];
  UiFace metrics_;                   // one face used only to measure text, never drawn
  unsigned long long faceTick_ = 0;
  std::vector<unsigned char> fontData;
  float s = 1.0f;   // GUI scale: everything is laid out on a virtual canvas and scaled here
  void setScale(float v){ s = (v > 0.05f) ? v : 1.0f; }
  float offX = 0.0f, offY = 0.0f;   // whole-canvas offset, used by the css slide transitions
  float mulA = 1.0f;                // whole-canvas alpha, for the slide fade
  size_t totalVerts = 0;            // vertices pushed since the last reset, for the frame bench

  void init(){
    prog = uiLink(
      "#version 330 core\n"
      "layout(location=0) in vec2 aPos;\nlayout(location=1) in vec4 aCol;\n"
      "out vec4 vCol; uniform vec2 uRes;\n"
      "void main(){ vec2 p = vec2(aPos.x/uRes.x*2.0-1.0, 1.0-aPos.y/uRes.y*2.0); gl_Position=vec4(p,0,1); vCol=aCol; }\n",
      "#version 330 core\nin vec4 vCol; out vec4 FragColor;\nvoid main(){ FragColor=vCol; }\n");
    uRes = glGetUniformLocation(prog, "uRes");
    glGenVertexArrays(1, &vao); glGenBuffers(1, &vbo);
    glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(UiVert), (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(UiVert), (void*)(2 * sizeof(float)));
    glBindVertexArray(0);

    tprog = uiLink(
      "#version 330 core\n"
      "layout(location=0) in vec2 aPos;\nlayout(location=1) in vec2 aUV;\nlayout(location=2) in vec4 aCol;\n"
      "out vec2 vUV; out vec4 vCol; uniform vec2 uRes;\n"
      "void main(){ vec2 p = vec2(aPos.x/uRes.x*2.0-1.0, 1.0-aPos.y/uRes.y*2.0); gl_Position=vec4(p,0,1); vUV=aUV; vCol=aCol; }\n",
      "#version 330 core\nin vec2 vUV; in vec4 vCol; out vec4 FragColor; uniform sampler2D uTex;\n"
      "void main(){ float a = texture(uTex, vUV).r; FragColor = vec4(vCol.rgb, vCol.a * a); }\n");
    tuRes = glGetUniformLocation(tprog, "uRes");
    tuTex = glGetUniformLocation(tprog, "uTex");
    glGenVertexArrays(1, &tvao); glGenBuffers(1, &tvbo);
    glBindVertexArray(tvao); glBindBuffer(GL_ARRAY_BUFFER, tvbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(UiTVert), (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(UiTVert), (void*)(2 * sizeof(float)));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(UiTVert), (void*)(4 * sizeof(float)));
    glBindVertexArray(0);
  }

  // ---------------------------------------------------------------- font
  bool loadFace(UiFace& f, float px){
    if(fontData.empty()) return false;
    int AW = (px <= 24.0f) ? 512 : (px <= 60.0f ? 1024 : 2048), AH = AW;
    for(int attempt = 0; attempt < 2; attempt++){
      std::vector<unsigned char> atlas((size_t)AW * AH, 0);
      stbtt_pack_context pc;
      bool packed = false;
      if(stbtt_PackBegin(&pc, atlas.data(), AW, AH, 0, 2, nullptr)){
        int ov = (px <= 28.0f) ? 2 : 1;       // oversample the small sizes, the big ones do not need it
        stbtt_PackSetOversampling(&pc, ov, ov);
        packed = stbtt_PackFontRange(&pc, fontData.data(), 0, px, 32, 95, f.ch) != 0;
        stbtt_PackEnd(&pc);
      }
      if(!packed){ if(AW < 2048){ AW = AH = (AW < 1024) ? 1024 : 2048; continue; } return false; }
      // small glyphs come out of the rasteriser with stems at 60-80% coverage, which reads as weak
      // grey text next to the shapes around it; a light coverage lift restores their weight
      for(size_t i = 0; i < atlas.size(); i++){
        int v = (int)((float)atlas[i] * 1.30f + 0.5f);
        atlas[i] = (unsigned char)(v > 255 ? 255 : v);
      }
      glGenTextures(1, &f.tex);
      glBindTexture(GL_TEXTURE_2D, f.tex);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, AW, AH, 0, GL_RED, GL_UNSIGNED_BYTE, atlas.data());
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      f.px = (int)(px + 0.5f); f.aw = AW; f.ah = AH; f.ok = true;
      f.pxExact = px;
      for(int i = 0; i < 95; i++) f.adv[i] = f.ch[i].xadvance;
      stbtt_fontinfo info;
      if(stbtt_InitFont(&info, fontData.data(), 0)){
        int a = 0, d = 0, g = 0;
        stbtt_GetFontVMetrics(&info, &a, &d, &g);
        float sc = stbtt_ScaleForPixelHeight(&info, px);
        f.ascent = (float)a * sc; f.descent = (float)d * sc; f.lineGap = (float)g * sc;
      }
      return true;
    }
    return false;
  }

  bool loadFont(const char* path){
    FILE* fp = fopen(path, "rb");
    if(!fp){ fprintf(stderr, "[ui] no font at %s - falling back to the bitmap face\n", path); return false; }
    fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    if(n <= 0){ fclose(fp); return false; }
    fontData.resize((size_t)n);
    size_t got = fread(fontData.data(), 1, (size_t)n, fp);
    fclose(fp);
    if(got != (size_t)n) return false;
    bool okm = loadFace(metrics_, 64.0f);
    fprintf(stderr, "[ui] font %s loaded (metrics=%d)\n", path, okm ? 1 : 0);
    return okm;
  }

  // the face for a given on-screen size, packed the first time it is needed
  int faceAt(float realPx){
    if(!metrics_.ok) return -1;
    if(realPx < 6.0f) realPx = 6.0f;
    if(realPx > 220.0f) realPx = 220.0f;
    realPx = floorf(realPx * 4.0f + 0.5f) * 0.25f;      // quarter-pixel steps, so the cache stays bounded
    for(int i = 0; i < kFaceN; i++){
      if(faces_[i].f.ok && fabsf(faces_[i].f.pxExact - realPx) < 0.01f){ faces_[i].used = ++faceTick_; return i; }
    }
    int slot = -1;
    for(int i = 0; i < kFaceN && slot < 0; i++) if(!faces_[i].f.ok) slot = i;
    if(slot < 0){
      unsigned long long best = ~0ull;
      for(int i = 0; i < kFaceN; i++){
        if(!tvf[i].empty()) continue;                    // never drop a face that still has glyphs queued
        if(faces_[i].used < best){ best = faces_[i].used; slot = i; }
      }
    }
    if(slot < 0) return -1;
    if(faces_[slot].f.ok){ glDeleteTextures(1, &faces_[slot].f.tex); faces_[slot].f = UiFace(); }
    if(!loadFace(faces_[slot].f, realPx)) return -1;
    faces_[slot].f.pxExact = realPx; faces_[slot].used = ++faceTick_;
    return slot;
  }

  // measurement uses the one metrics face: advances scale linearly, so no face has to be packed
  // just to work out how wide a string is
  float measureK(float scale) const { return pxForScale(scale) / (metrics_.ok ? metrics_.pxExact : 64.0f); }

  // ---------------------------------------------------------------- drawing
  void quad(float x, float y, float w, float h, float r, float g, float b, float a = 1.0f){
    UiVert p0{x,y,r,g,b,a}, p1{x+w,y,r,g,b,a}, p2{x+w,y+h,r,g,b,a}, p3{x,y+h,r,g,b,a};
    v.push_back(p0); v.push_back(p1); v.push_back(p2);
    v.push_back(p0); v.push_back(p2); v.push_back(p3);
  }
  void frame(float x, float y, float w, float h, float th, float r, float g, float b, float a = 1.0f){
    quad(x, y, w, th, r, g, b, a); quad(x, y + h - th, w, th, r, g, b, a);
    quad(x, y, th, h, r, g, b, a); quad(x + w - th, y, th, h, r, g, b, a);
  }
  // a quad rotated about its own centre (the web build's transform:rotate(-.8deg) on the note)
  void quadRot(float cx, float cy, float w, float h, float deg, float r, float g, float b, float a = 1.0f){
    float t = deg * 0.0174533f, c = std::cos(t), sn = std::sin(t);
    float hx = w * 0.5f, hy = h * 0.5f;
    auto put = [&](float lx, float ly){
      float px = lx * c - ly * sn, py = lx * sn + ly * c;
      v.push_back(UiVert{cx + px, cy + py, r, g, b, a});
    };
    put(-hx, -hy); put(hx, -hy); put(hx, hy);
    put(-hx, -hy); put(hx, hy); put(-hx, hy);
  }
  void disc(float cx, float cy, float rad, float r, float g, float b, float a = 1.0f, int seg = 36){
    for(int i = 0; i < seg; i++){
      float a0 = 6.2831853f * (float)i / (float)seg, a1 = 6.2831853f * (float)(i + 1) / (float)seg;
      UiVert c{cx, cy, r, g, b, a};
      UiVert p0{cx + std::cos(a0) * rad, cy + std::sin(a0) * rad, r, g, b, a};
      UiVert p1{cx + std::cos(a1) * rad, cy + std::sin(a1) * rad, r, g, b, a};
      v.push_back(c); v.push_back(p0); v.push_back(p1);
    }
  }
  // a radial falloff in one fan: centre alpha, rim zero. Two of these replace a
  // stack of nested discs, which cost a dozen full-screen blends per glow.
  void discFade(float cx, float cy, float rad, float r, float g, float b, float aCenter, int seg = 40){
    for(int i = 0; i < seg; i++){
      float a0 = 6.2831853f * (float)i / (float)seg, a1 = 6.2831853f * (float)(i + 1) / (float)seg;
      UiVert c{cx, cy, r, g, b, aCenter};
      UiVert p0{cx + std::cos(a0) * rad, cy + std::sin(a0) * rad, r, g, b, 0.0f};
      UiVert p1{cx + std::cos(a1) * rad, cy + std::sin(a1) * rad, r, g, b, 0.0f};
      v.push_back(c); v.push_back(p0); v.push_back(p1);
    }
  }

  // a triangle pointing along angle (0 = up), for the compass arrows
  void tri(float cx, float cy, float size, float ang, float r, float g, float b, float a = 1.0f){
    float c = std::cos(ang), sn = std::sin(ang);
    auto put = [&](float lx, float ly){
      float px = lx * c - ly * sn, py = lx * sn + ly * c;
      v.push_back(UiVert{cx + px, cy + py, r, g, b, a});
    };
    put(0, -size); put(size * 0.62f, size * 0.7f); put(-size * 0.62f, size * 0.7f);
  }

  // a diamond, as the web build's rule marker
  void diamond(float cx, float cy, float r, float g, float b, float a = 1.0f, float rad = 4.0f){
    UiVert p0{cx, cy - rad, r, g, b, a}, p1{cx + rad, cy, r, g, b, a}, p2{cx, cy + rad, r, g, b, a}, p3{cx - rad, cy, r, g, b, a};
    v.push_back(p0); v.push_back(p1); v.push_back(p2);
    v.push_back(p0); v.push_back(p2); v.push_back(p3);
  }

  // ---------------------------------------------------------------- text
  // scale keeps its old meaning: the bitmap face was 6 px wide per character,
  // so scale 2 is about a 12 px cap height. Map that onto a real point size.
  static float pxForScale(float scale){ return 11.5f * scale; }
  // the real height of one line at this scale, so a layout can place the next row below it instead of
  // guessing an offset. Uses the same face the text will use, so the two always agree.
  float lineHeight(float scale){
    if(!metrics_.ok) return 8.0f * scale;          // the bitmap fallback face
    const UiFace& f = metrics_;
    return (f.ascent - f.descent + f.lineGap) * measureK(scale);
  }

  float textWidth(const char* s, float scale){
    if(!metrics_.ok) return (float)strlen(s) * 6.0f * scale;
    const UiFace& f = metrics_;
    float k = measureK(scale);
    float w = 0.0f;
    for(const char* q = s; *q; ++q){
      int c = (unsigned char)*q;
      if(c < 32 || c > 126) c = '?';
      w += f.adv[c - 32];
    }
    return w * k;
  }

  void text(float x, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    if(!metrics_.ok){ textBitmap(x, y, s, scale, r, g, b, a); return; }
    float pv = pxForScale(scale);
    int fi = faceAt(pv * this->s);
    if(fi < 0){ textBitmap(x, y, s, scale, r, g, b, a); return; }
    const UiFace& f = faces_[fi].f;
    float k = pv / faces_[fi].f.pxExact;      // the canvas is scaled by s at upload, so this is 1/s
    float xpos = 0.0f, ypos = 0.0f;
    float yTop = y + f.ascent * k;    // callers pass the top of the line, glyphs hang off the baseline
    for(const char* q = s; *q; ++q){
      int c = (unsigned char)*q;
      if(c < 32 || c > 126) c = '?';
      stbtt_aligned_quad qd;
      stbtt_GetPackedQuad(f.ch, f.aw, f.ah, c - 32, &xpos, &ypos, &qd, 0);
      float x0 = x + qd.x0 * k, y0 = yTop + qd.y0 * k, x1 = x + qd.x1 * k, y1 = yTop + qd.y1 * k;
      // put each glyph on the device pixel grid: a glyph drawn at its own raster size then lands
      // texel for texel instead of being smeared across a fraction of a pixel
      {
        float canv = this->s;                 // the string parameter is called s too
        float inv = 1.0f / canv;
        float sx = floorf(x0 * canv + 0.5f) * inv, sy = floorf(y0 * canv + 0.5f) * inv;
        x1 = sx + (x1 - x0); y1 = sy + (y1 - y0);
        x0 = sx; y0 = sy;
      }
      if(x1 > x0 && y1 > y0){
        UiTVert p0{x0,y0,qd.s0,qd.t0,r,g,b,a}, p1{x1,y0,qd.s1,qd.t0,r,g,b,a};
        UiTVert p2{x1,y1,qd.s1,qd.t1,r,g,b,a}, p3{x0,y1,qd.s0,qd.t1,r,g,b,a};
        std::vector<UiTVert>& dst = tvf[fi];
        dst.push_back(p0); dst.push_back(p1); dst.push_back(p2);
        dst.push_back(p0); dst.push_back(p2); dst.push_back(p3);
      }
    }
  }
  // fake a heavier weight the way the browser's bold caps read: draw twice, a hair apart
  void textBold(float x, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    text(x, y, s, scale, r, g, b, a);
    text(x + std::max(0.7f, 0.55f * scale), y, s, scale, r, g, b, a * 0.85f);
  }
  void textCentered(float cx, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    text(cx - textWidth(s, scale) * 0.5f, y, s, scale, r, g, b, a);
  }
  void textCenteredBold(float cx, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    textBold(cx - textWidth(s, scale) * 0.5f, y, s, scale, r, g, b, a);
  }
  float trackedWidth(const char* s, float scale, float track){
    int n = (int)strlen(s); if(n <= 0) return 0.0f;
    return textWidth(s, scale) + (float)(n - 1) * track;
  }
  void textTracked(float x, float y, const char* s, float scale, float track, float r, float g, float b, float a = 1.0f){
    if(!metrics_.ok){ float cx = x; for(const char* q = s; *q; ++q){ char one[2] = { *q, 0 }; textBitmap(cx, y, one, scale, r, g, b, a); cx += 6.0f * scale + track; } return; }
    const UiFace& f = metrics_;
    float k = measureK(scale);
    float pen = x;
    for(const char* q = s; *q; ++q){
      char one[2] = { *q, 0 };
      text(pen, y, one, scale, r, g, b, a);
      int c = (unsigned char)*q;
      if(c < 32 || c > 126) c = '?';
      pen += f.adv[c - 32] * k + track;
    }
  }
  void textTrackedCentered(float cx, float y, const char* s, float scale, float track, float r, float g, float b, float a = 1.0f){
    textTracked(cx - trackedWidth(s, scale, track) * 0.5f, y, s, scale, track, r, g, b, a);
  }
  // One tracked line that has to stay inside maxW: shrink it a little first, then cut
  // characters and end with "...". Nothing is ever drawn past x + maxW.
  // Returns the width actually drawn, so a caller can align a click box to it.
  float textTrackedFit(float x, float y, const char* s, float scale, float track, float maxW,
                       float r, float g, float b, float a = 1.0f){
    if(!s || !*s || maxW <= 1.0f) return 0.0f;
    float sc = scale;
    float w = trackedWidth(s, sc, track);
    for(int i = 0; i < 8 && w > maxW && sc > scale * 0.94f; i++){
      sc *= 0.97f;
      w = trackedWidth(s, sc, track);
    }
    if(w <= maxW){ textTracked(x, y, s, sc, track, r, g, b, a); return w; }
    size_t n = strlen(s);
    if(n > 240) n = 240;
    char t[264];
    for(size_t k = n; k > 0; k--){
      size_t m = k;
      while(m > 0 && s[m - 1] == ' ') m--;
      if(m == 0) break;
      snprintf(t, sizeof t, "%.*s...", (int)m, s);
      float tw = trackedWidth(t, sc, track);
      if(tw <= maxW){ textTracked(x, y, t, sc, track, r, g, b, a); return tw; }
    }
    return 0.0f;
  }

  // the old 5x7 bitmap face, kept as the fallback when no font file is present
  void textBitmap(float x, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    static char buf[65536];
    int nq = stb_easy_font_print(0, 0, (char*)s, nullptr, buf, sizeof buf);
    struct QV { float x, y, z; unsigned char c[4]; };
    QV* q = (QV*)buf;
    for(int i = 0; i < nq; i++){
      QV* t = q + i * 4;
      float xs[4], ys[4];
      for(int k = 0; k < 4; k++){ xs[k] = x + t[k].x * scale; ys[k] = y + t[k].y * scale; }
      UiVert p0{xs[0],ys[0],r,g,b,a}, p1{xs[1],ys[1],r,g,b,a}, p2{xs[2],ys[2],r,g,b,a}, p3{xs[3],ys[3],r,g,b,a};
      v.push_back(p0); v.push_back(p1); v.push_back(p2);
      v.push_back(p0); v.push_back(p2); v.push_back(p3);
    }
  }

  void flush(int W, int H){
    totalVerts += v.size();
    for(int i = 0; i < kFaceN; i++) totalVerts += tvf[i].size();
    glDisable(GL_DEPTH_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if(!v.empty()){
      if(s != 1.0f || mulA != 1.0f)
        for(size_t i = 0; i < v.size(); i++){ v[i].x = (v[i].x + offX) * s; v[i].y = (v[i].y + offY) * s; v[i].a *= mulA; }
      glUseProgram(prog); glUniform2f(uRes, (float)W, (float)H);
      glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(UiVert)), v.data(), GL_STREAM_DRAW);
      glDrawArrays(GL_TRIANGLES, 0, (GLsizei)v.size());
      glBindVertexArray(0); v.clear();
    }
    if(s != 1.0f || mulA != 1.0f){
      for(int f = 0; f < kFaceN; f++)
        for(size_t i = 0; i < tvf[f].size(); i++){ tvf[f][i].x = (tvf[f][i].x + offX) * s; tvf[f][i].y = (tvf[f][i].y + offY) * s; tvf[f][i].a *= mulA; }
    }
    auto drawText = [&](std::vector<UiTVert>& list, const UiFace& f){
      if(list.empty() || !f.ok) return;
      glUseProgram(tprog); glUniform2f(tuRes, (float)W, (float)H);
      glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, f.tex);
      glUniform1i(tuTex, 0);
      glBindVertexArray(tvao); glBindBuffer(GL_ARRAY_BUFFER, tvbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(list.size() * sizeof(UiTVert)), list.data(), GL_STREAM_DRAW);
      glDrawArrays(GL_TRIANGLES, 0, (GLsizei)list.size());
      glBindVertexArray(0);
      list.clear();
    };
    for(int i = 0; i < kFaceN; i++) drawText(tvf[i], faces_[i].f);
  }
};
