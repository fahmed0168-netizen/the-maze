#pragma once
#include <glad/gl.h>
#include <vector>
#include <cmath>
#include <cstring>
#include <cstdio>
#include "stb_easy_font.h"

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

/* Immediate-mode 2D layer for the HUD and the menus: solid quads plus stb_easy_font text. */
struct UiBatch {
  std::vector<UiVert> v;
  GLuint vao = 0, vbo = 0, prog = 0;
  GLint uRes = -1;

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
  }
  void quad(float x, float y, float w, float h, float r, float g, float b, float a = 1.0f){
    UiVert p0{x,y,r,g,b,a}, p1{x+w,y,r,g,b,a}, p2{x+w,y+h,r,g,b,a}, p3{x,y+h,r,g,b,a};
    v.push_back(p0); v.push_back(p1); v.push_back(p2);
    v.push_back(p0); v.push_back(p2); v.push_back(p3);
  }
  void frame(float x, float y, float w, float h, float th, float r, float g, float b, float a = 1.0f){
    quad(x, y, w, th, r, g, b, a); quad(x, y + h - th, w, th, r, g, b, a);
    quad(x, y, th, h, r, g, b, a); quad(x + w - th, y, th, h, r, g, b, a);
  }
  float textWidth(const char* s, float scale){ return (float)strlen(s) * 6.0f * scale; }
  void text(float x, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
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
  void textCentered(float cx, float y, const char* s, float scale, float r, float g, float b, float a = 1.0f){
    text(cx - textWidth(s, scale) * 0.5f, y, s, scale, r, g, b, a);
  }
  float trackedWidth(const char* s, float scale, float track){
    int n = (int)strlen(s); if(n <= 0) return 0.0f;
    return (float)n * 6.0f * scale + (float)(n - 1) * track;
  }
  // the web build letterspaces its caps; stb_easy_font is fixed advance, so step by hand
  void textTracked(float x, float y, const char* s, float scale, float track, float r, float g, float b, float a = 1.0f){
    float cx = x;
    for(const char* q = s; *q; ++q){ char one[2] = { *q, 0 }; text(cx, y, one, scale, r, g, b, a); cx += 6.0f * scale + track; }
  }
  void textTrackedCentered(float cx, float y, const char* s, float scale, float track, float r, float g, float b, float a = 1.0f){
    textTracked(cx - trackedWidth(s, scale, track) * 0.5f, y, s, scale, track, r, g, b, a);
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
  void flush(int W, int H){
    if(v.empty()) return;
    glUseProgram(prog); glUniform2f(uRes, (float)W, (float)H);
    glDisable(GL_DEPTH_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(UiVert)), v.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)v.size());
    glBindVertexArray(0); v.clear();
  }
};
