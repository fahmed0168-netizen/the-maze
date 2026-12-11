// Skinned monster mesh (the CC0 KayKit skeleton hunter) with CPU skinning.
// The .skel file is built offline from the pack's glTF by tools/skel_convert.py; it carries the
// mesh, the joint hierarchy baked into per-frame joint matrices, and the animations we ship.
// Skinning runs on the CPU into a dynamic VBO: one hunter is ~6k verts, and only the frames the
// animation actually changes are re-skinned, so a slow GPU is never asked to do more than before.
#pragma once
#include <glad/gl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>

struct SkelAnim { char name[32]; int frames; int offset; };   // offset in floats into animMats

struct SkelModel {
  bool ok = false;
  int jointCount = 0, vertCount = 0, indexCount = 0, animCount = 0, fps = 24;
  SkelAnim anims[4];
  std::vector<float> bindMats;     // jointCount * 16, the rest pose
  std::vector<float> animMats;     // all sampled frames, jointCount * 16 each
  std::vector<float> orig;         // vertCount * 11: bind pos, normal, uv, vertex colour
  std::vector<float> buf;          // vertCount * 11: what actually goes to the GPU
  std::vector<unsigned char> jw;   // vertCount * 8: 4 joint indices then 4 weights (0..255)
  std::vector<unsigned int> vidx;
  GLuint vao = 0, vbo = 0, ibo = 0;
  bool idx16 = false;              // ES 2.0 without OES_element_index_uint uploads 16-bit indices
  float height = 1.0f, minY = 0.0f;
  int lastAnim = -1, lastFrame = -1;

  int animIndex(const char* name) const {
    for(int i = 0; i < animCount; i++) if(!std::strcmp(anims[i].name, name)) return i;
    return animCount > 0 ? 0 : -1;
  }
};

static bool skelLoad(const std::string& path, SkelModel& m){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if(sz < 64){ fclose(f); return false; }
  std::vector<unsigned char> d((size_t)sz);
  size_t got = fread(d.data(), 1, (size_t)sz, f);
  fclose(f);
  if(got != (size_t)sz) return false;
  const unsigned char* p = d.data();
  if(std::memcmp(p, "MSKL", 4) != 0) return false;
  uint32_t hdr[6];
  std::memcpy(hdr, p + 4, 24);
  if(hdr[0] != 2 || hdr[4] > 4) return false;
  m.jointCount = (int)hdr[1];
  m.vertCount = (int)hdr[2];
  m.indexCount = (int)hdr[3];
  m.animCount = (int)hdr[4];
  // every slot starts empty. The file only fills animCount of them, and reading a slot it did
  // not fill was how uninitialised bytes reached the load line in the console.
  for(int i = 0; i < 4; i++){ m.anims[i].name[0] = 0; m.anims[i].frames = 0; m.anims[i].offset = 0; }
  m.fps = (int)hdr[5];
  size_t off = 28;
  for(int i = 0; i < m.animCount; i++){
    std::memcpy(m.anims[i].name, p + off, 32);
    m.anims[i].name[31] = 0;
    m.anims[i].offset = 0;
    off += 32;
  }
  for(int i = 0; i < m.animCount; i++){
    uint32_t fc = 0;
    std::memcpy(&fc, p + off, 4);
    m.anims[i].frames = (int)fc;
    off += 4;
  }
  size_t bindFloats = (size_t)m.jointCount * 16;
  m.bindMats.assign(bindFloats, 0.0f);
  std::memcpy(m.bindMats.data(), p + off, bindFloats * sizeof(float));
  off += bindFloats * sizeof(float);
  size_t total = 0;
  for(int i = 0; i < m.animCount; i++){ m.anims[i].offset = (int)total; total += (size_t)m.anims[i].frames * bindFloats; }
  m.animMats.assign(total, 0.0f);
  std::memcpy(m.animMats.data(), p + off, total * sizeof(float));
  off += total * sizeof(float);
  size_t vsz = (size_t)m.vertCount * 44;
  if(off + vsz + (size_t)m.indexCount * 4 > d.size()) return false;
  m.orig.assign((size_t)m.vertCount * 11, 0.0f);
  m.jw.assign((size_t)m.vertCount * 8, 0);
  float mnY = 1e9f, mxY = -1e9f;
  for(int v = 0; v < m.vertCount; v++){
    const unsigned char* r = p + off + (size_t)v * 44;
    float* o = &m.orig[(size_t)v * 11];
    std::memcpy(o, r, 32);
    std::memcpy(&m.jw[(size_t)v * 8], r + 32, 8);
    o[8] = r[40] / 255.0f; o[9] = r[41] / 255.0f; o[10] = r[42] / 255.0f;
  }
  // bounds of the REST POSE as it is actually drawn: the bind matrices can carry the pack's own
  // unit scale, so measuring the raw mesh vertices would be wrong for some models
  for(int v = 0; v < m.vertCount; v++){
    const float* o = &m.orig[(size_t)v * 11];
    const unsigned char* j = &m.jw[(size_t)v * 8];
    float ry = 0.0f;
    for(int k = 0; k < 4; k++){
      float w = (float)j[4 + k] * (1.0f / 255.0f);
      if(w <= 0.0f) continue;
      int ji = (int)j[k];
      if(ji < 0 || ji >= m.jointCount) continue;
      const float* M = &m.bindMats[(size_t)ji * 16];
      ry += w * (M[1] * o[0] + M[5] * o[1] + M[9] * o[2] + M[13]);
    }
    if(ry < mnY) mnY = ry;
    if(ry > mxY) mxY = ry;
  }
  off += vsz;
  m.vidx.assign((size_t)m.indexCount, 0);
  std::memcpy(m.vidx.data(), p + off, (size_t)m.indexCount * 4);
  m.buf = m.orig;
  m.minY = mnY;
  m.height = (mxY - mnY) > 0.01f ? (mxY - mnY) : 1.0f;

  glGenVertexArrays(1, &m.vao);
  glGenBuffers(1, &m.vbo);
  glGenBuffers(1, &m.ibo);
  glBindVertexArray(m.vao);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m.buf.size() * sizeof(float)), m.buf.data(), GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
#ifdef MAZE_GLES2
  // ES 2.0 only allows 32-bit indices through OES_element_index_uint, and Mali-400 does not have it:
  // a 32-bit draw is rejected outright and the model simply never appears. Small enough meshes go up
  // as 16-bit instead.
  {
    unsigned int maxIdx = 0;
    for(size_t i = 0; i < m.vidx.size(); i++) if(m.vidx[i] > maxIdx) maxIdx = m.vidx[i];
    if(maxIdx < 65535u){
      std::vector<unsigned short> i16(m.vidx.size());
      for(size_t i = 0; i < m.vidx.size(); i++) i16[i] = (unsigned short)m.vidx[i];
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(i16.size() * sizeof(unsigned short)), i16.data(), GL_STATIC_DRAW);
      m.idx16 = true;
    } else {
      fprintf(stderr, "[skel] mesh needs 32-bit indices (%u) and this ES 2.0 driver may refuse them\n", maxIdx);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(m.vidx.size() * sizeof(unsigned int)), m.vidx.data(), GL_STATIC_DRAW);
    }
  }
#else
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(m.vidx.size() * sizeof(unsigned int)), m.vidx.data(), GL_STATIC_DRAW);
#endif
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 11 * sizeof(float), (void*)0);
  glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 11 * sizeof(float), (void*)(3 * sizeof(float)));
  glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 11 * sizeof(float), (void*)(6 * sizeof(float)));
  glEnableVertexAttribArray(3); glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, 11 * sizeof(float), (void*)(8 * sizeof(float)));
  glBindVertexArray(0);
  m.ok = true;
  return true;
}

// Re-skin at animation time t. Skips the work when the frame has not changed, so a 24 fps clip
// costs 24 skins a second no matter what the render rate is.
static void skelSkin(SkelModel& m, int anim, float t){
  if(!m.ok || anim < 0 || anim >= m.animCount) return;
  int frames = m.anims[anim].frames;
  if(frames < 1) return;
  int fr = (int)(t * (float)m.fps) % frames;
  if(fr < 0) fr = 0;
  if(anim == m.lastAnim && fr == m.lastFrame) return;
  m.lastAnim = anim;
  m.lastFrame = fr;
  // the clip offset is stored in floats (frames * joints * 16), the same units the loader writes,
  // so only the frame term needs the 16 here
  const float* mats = &m.animMats[(size_t)m.anims[anim].offset + (size_t)fr * (size_t)m.jointCount * 16];
  for(int v = 0; v < m.vertCount; v++){
    const float* o = &m.orig[(size_t)v * 11];
    const unsigned char* j = &m.jw[(size_t)v * 8];
    float ox = o[0], oy = o[1], oz = o[2], nx = o[3], ny = o[4], nz = o[5];
    float rx = 0, ry = 0, rz = 0, rn = 0, rny = 0, rnz = 0;
    for(int k = 0; k < 4; k++){
      float w = (float)j[4 + k] * (1.0f / 255.0f);
      if(w <= 0.0f) continue;
      int ji = (int)j[k];
      if(ji < 0 || ji >= m.jointCount) continue;
      const float* M = mats + (size_t)ji * 16;
      rx += w * (M[0] * ox + M[4] * oy + M[8] * oz + M[12]);
      ry += w * (M[1] * ox + M[5] * oy + M[9] * oz + M[13]);
      rz += w * (M[2] * ox + M[6] * oy + M[10] * oz + M[14]);
      rn += w * (M[0] * nx + M[4] * ny + M[8] * nz);
      rny += w * (M[1] * nx + M[5] * ny + M[9] * nz);
      rnz += w * (M[2] * nx + M[6] * ny + M[10] * nz);
    }
    float* b = &m.buf[(size_t)v * 11];
    b[0] = rx; b[1] = ry; b[2] = rz;
    float l = std::sqrt(rn * rn + rny * rny + rnz * rnz);
    if(l > 1e-6f){ rn /= l; rny /= l; rnz /= l; }
    b[3] = rn; b[4] = rny; b[5] = rnz;
    b[8] = o[8]; b[9] = o[9]; b[10] = o[10];
  }
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(m.buf.size() * sizeof(float)), m.buf.data());
}
