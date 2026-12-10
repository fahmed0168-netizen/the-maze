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
  bool ok = false;
  stbtt_packedchar ch[95] = {};
  float adv[95] = {};
};

/* Immediate-mode 2D layer for the HUD and the menus: solid quads, soft discs, and
   text from a real TrueType face (anti-aliased) instead of the blocky 5x7 bitmap font. */
struct UiBatch {
  std::vector<UiVert> v;
  std::vector<UiTVert> tv, tvBig;
  GLuint vao = 0, vbo = 0, prog = 0;
  GLint uRes = -1;
  // textured (text) pass
  GLuint tvao = 0, tvbo = 0, tprog = 0;
  GLint tuRes = -1, tuTex = -1;
  UiFace small_, big_;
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
  bool loadFace(UiFace& f, int px){
    if(fontData.empty()) return false;
    const int AW = 1024, AH = 1024;
    std::vector<unsigned char> atlas((size_t)AW * AH, 0);
    stbtt_pack_context pc;
    if(!stbtt_PackBegin(&pc, atlas.data(), AW, AH, 0, 2, nullptr)) return false;
    stbtt_PackSetOversampling(&pc, 2, 2);
    if(!stbtt_PackFontRange(&pc, fontData.data(), 0, (float)px, 32, 95, f.ch)){ stbtt_PackEnd(&pc); return false; }
    stbtt_PackEnd(&pc);
    glGenTextures(1, &f.tex);
    glBindTexture(GL_TEXTURE_2D, f.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, AW, AH, 0, GL_RED, GL_UNSIGNED_BYTE, atlas.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f.px = px; f.aw = AW; f.ah = AH; f.ok = true;
    for(int i = 0; i < 95; i++) f.adv[i] = f.ch[i].xadvance;
    stbtt_fontinfo info;
    if(stbtt_InitFont(&info, fontData.data(), 0)){
      int a = 0, d = 0, g = 0;
      stbtt_GetFontVMetrics(&info, &a, &d, &g);
      float sc = stbtt_ScaleForPixelHeight(&info, (float)px);
      f.ascent = (float)a * sc; f.descent = (float)d * sc; f.lineGap = (float)g * sc;
    }
    return true;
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
    bool a = loadFace(small_, 22);
    bool b = loadFace(big_, 64);
    fprintf(stderr, "[ui] font %s loaded (small=%d big=%d)\n", path, a ? 1 : 0, b ? 1 : 0);
    return a || b;
  }

  const UiFace& faceFor(float px, float* k) const {
    if(px >= 26.0f && big_.ok){ *k = px / (float)big_.px; return big_; }
    if(small_.ok){ *k = px / (float)small_.px; return small_; }
    *k = px / (float)(big_.ok ? big_.px : 22);
    return big_.ok ? big_ : small_;
  }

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
    float k = 1.0f; const UiFace& f = faceFor(pxForScale(scale), &k);
    if(!f.ok) return 8.0f * scale;                 // the bitmap fallback face
    return (f.ascent - f.descent + f.lineGap) * k;
  }

  float textWidth(const char* s, float scale){
    float k = 1.0f; const UiFace& f = faceFor(pxForScale(scale), &k);
    if(!f.ok) return (float)strlen(s) * 6.0f * scale;
    float w = 0.0f;
    for(const char* q = s; *q; ++q){
      int c = (unsigned char)*q;
      if(c < 32 || c > 126) c = '?';
      w += f.adv[c - 32];
    }
    return w * k;
  }

  void text(float x, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    float k = 1.0f; const UiFace& f = faceFor(pxForScale(scale), &k);
    if(!f.ok){ textBitmap(x, y, s, scale, r, g, b, a); return; }
    float xpos = 0.0f, ypos = 0.0f;
    float yTop = y + f.ascent * k;    // callers pass the top of the line, glyphs hang off the baseline
    for(const char* q = s; *q; ++q){
      int c = (unsigned char)*q;
      if(c < 32 || c > 126) c = '?';
      stbtt_aligned_quad qd;
      stbtt_GetPackedQuad(f.ch, f.aw, f.ah, c - 32, &xpos, &ypos, &qd, 0);
      float x0 = x + qd.x0 * k, y0 = yTop + qd.y0 * k, x1 = x + qd.x1 * k, y1 = yTop + qd.y1 * k;
      if(x1 > x0 && y1 > y0){
        UiTVert p0{x0,y0,qd.s0,qd.t0,r,g,b,a}, p1{x1,y0,qd.s1,qd.t0,r,g,b,a};
        UiTVert p2{x1,y1,qd.s1,qd.t1,r,g,b,a}, p3{x0,y1,qd.s0,qd.t1,r,g,b,a};
        std::vector<UiTVert>& dst = (&f == &big_) ? tvBig : tv;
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
    float k = 1.0f; const UiFace& f = faceFor(pxForScale(scale), &k);
    if(!f.ok){ float cx = x; for(const char* q = s; *q; ++q){ char one[2] = { *q, 0 }; textBitmap(cx, y, one, scale, r, g, b, a); cx += 6.0f * scale + track; } return; }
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
    totalVerts += v.size() + tv.size() + tvBig.size();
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
      for(size_t i = 0; i < tv.size(); i++){ tv[i].x = (tv[i].x + offX) * s; tv[i].y = (tv[i].y + offY) * s; tv[i].a *= mulA; }
      for(size_t i = 0; i < tvBig.size(); i++){ tvBig[i].x = (tvBig[i].x + offX) * s; tvBig[i].y = (tvBig[i].y + offY) * s; tvBig[i].a *= mulA; }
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
    drawText(tv, small_);
    drawText(tvBig, big_);
  }
};
