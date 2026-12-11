// Minimal OBJ loader for the CC0 monster models (positions + normals, fan triangulation).
#pragma once
#include <glad/gl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>

struct ObjMesh {
  GLuint vao = 0, vbo = 0;
  int count = 0;
  float height = 1.0f, radius = 1.0f, minY = 0.0f;
  bool ok = false;
};

static bool objLoad(const std::string& path, ObjMesh& m){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  std::vector<float> P, N, T;      // flat xyz / uv pairs
  std::vector<float> out;          // interleaved 8 floats
  char line[1024];
  float minY = 1e9f, maxY = -1e9f, maxR = 0.0f;
  while(fgets(line, sizeof line, f)){
    if(line[0] == 'v' && line[1] == ' '){
      float x = 0, y = 0, z = 0;
      if(sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3){
        P.push_back(x); P.push_back(y); P.push_back(z);
        if(y < minY) minY = y;
        if(y > maxY) maxY = y;
        float r = std::sqrt(x * x + z * z);
        if(r > maxR) maxR = r;
      }
    } else if(line[0] == 'v' && line[1] == 'n'){
      float x = 0, y = 0, z = 0;
      if(sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3){ N.push_back(x); N.push_back(y); N.push_back(z); }
    } else if(line[0] == 'v' && line[1] == 't'){
      float u = 0, v = 0;
      if(sscanf(line + 2, "%f %f", &u, &v) == 2){ T.push_back(u); T.push_back(v); }
    } else if(line[0] == 'f' && line[1] == ' '){
      int idx[32][3]; int nv = 0;
      char* p = line + 2;
      while(*p && nv < 32){
        while(*p == ' ' || *p == '\t') p++;
        if(!*p || *p == '\n' || *p == '\r') break;
        int vi = 0, ti = 0, ni = 0;
        char* end = nullptr;
        vi = (int)strtol(p, &end, 10); p = end;
        if(*p == '/'){ p++; if(*p != '/'){ ti = (int)strtol(p, &end, 10); p = end; } if(*p == '/'){ p++; ni = (int)strtol(p, &end, 10); p = end; } }
        if(vi == 0) break;
        if(vi < 0) vi = (int)(P.size() / 3) + vi + 1;
        if(ti < 0) ti = (int)(T.size() / 2) + ti + 1;
        if(ni < 0) ni = (int)(N.size() / 3) + ni + 1;
        idx[nv][0] = vi; idx[nv][1] = ti; idx[nv][2] = ni; nv++;
      }
      for(int i = 1; i + 1 < nv; i++){
        int tri[3] = { 0, i, i + 1 };
        float nx = 0, ny = 0, nz = 0;
        if(idx[tri[0]][2] == 0){
          float ax = P[(idx[tri[1]][0] - 1) * 3 + 0] - P[(idx[tri[0]][0] - 1) * 3 + 0];
          float ay = P[(idx[tri[1]][0] - 1) * 3 + 1] - P[(idx[tri[0]][0] - 1) * 3 + 1];
          float az = P[(idx[tri[1]][0] - 1) * 3 + 2] - P[(idx[tri[0]][0] - 1) * 3 + 2];
          float bx = P[(idx[tri[2]][0] - 1) * 3 + 0] - P[(idx[tri[0]][0] - 1) * 3 + 0];
          float by = P[(idx[tri[2]][0] - 1) * 3 + 1] - P[(idx[tri[0]][0] - 1) * 3 + 1];
          float bz = P[(idx[tri[2]][0] - 1) * 3 + 2] - P[(idx[tri[0]][0] - 1) * 3 + 2];
          nx = ay * bz - az * by; ny = az * bx - ax * bz; nz = ax * by - ay * bx;
          float l = std::sqrt(nx * nx + ny * ny + nz * nz);
          if(l > 1e-6f){ nx /= l; ny /= l; nz /= l; }
        }
        for(int k = 0; k < 3; k++){
          int a = idx[tri[k]][0], t = idx[tri[k]][1], n = idx[tri[k]][2];
          float px = 0, py = 0, pz = 0, u = 0, v = 0, vnx = nx, vny = ny, vnz = nz;
          if(a >= 1 && a * 3 - 1 <= (int)P.size()){ px = P[a * 3 - 3]; py = P[a * 3 - 2]; pz = P[a * 3 - 1]; }
          if(t >= 1 && t * 2 - 1 <= (int)T.size()){ u = T[t * 2 - 2]; v = T[t * 2 - 1]; }
          if(n >= 1 && n * 3 - 1 <= (int)N.size()){ vnx = N[n * 3 - 3]; vny = N[n * 3 - 2]; vnz = N[n * 3 - 1]; }
          out.push_back(px); out.push_back(py); out.push_back(pz);
          out.push_back(vnx); out.push_back(vny); out.push_back(vnz);
          out.push_back(u); out.push_back(v);
        }
      }
    }
  }
  fclose(f);
  if(out.empty()) return false;
  glGenVertexArrays(1, &m.vao);
  glGenBuffers(1, &m.vbo);
  glBindVertexArray(m.vao);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, out.size() * sizeof(float), out.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
  glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
  glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
  glBindVertexArray(0);
  m.count = (int)(out.size() / 8);
  m.height = (maxY > minY) ? (maxY - minY) : 1.0f;
  m.radius = (maxR > 0.01f) ? maxR : 1.0f;
  m.minY = minY;
  m.ok = true;
  return true;
}

// A surface of revolution from a 2D profile, for the item models. The profile is (radius, y)
// pairs from the bottom up; the mesh gets a normal per band and a UV, in the same interleaved
// layout objLoad produces, so it draws through exactly the same path.
static bool latheBuild(const float* prof, int n, int slices, ObjMesh& m){
  if(!prof || n < 2 || slices < 3) return false;
  std::vector<float> out;
  float minY = 1e9f, maxY = -1e9f, maxR = 0.0f;
  for(int i = 0; i < n; i++){
    if(prof[i * 2 + 1] < minY) minY = prof[i * 2 + 1];
    if(prof[i * 2 + 1] > maxY) maxY = prof[i * 2 + 1];
    if(prof[i * 2] > maxR) maxR = prof[i * 2];
  }
  auto push = [&](float x, float y, float z, float nx, float ny, float nz, float u, float v){
    out.push_back(x); out.push_back(y); out.push_back(z);
    out.push_back(nx); out.push_back(ny); out.push_back(nz);
    out.push_back(u); out.push_back(v);
  };
  for(int i = 0; i + 1 < n; i++){
    float r0 = prof[i * 2], y0 = prof[i * 2 + 1];
    float r1 = prof[(i + 1) * 2], y1 = prof[(i + 1) * 2 + 1];
    float dr = r1 - r0, dy = y1 - y0;
    float nl = std::sqrt(dr * dr + dy * dy);
    float nr = (nl > 1e-6f) ? (dy / nl) : 0.0f, ny = (nl > 1e-6f) ? (-dr / nl) : 1.0f;
    if(nr == 0.0f && ny == 0.0f) ny = 1.0f;
    float v0 = (float)i / (float)(n - 1), v1 = (float)(i + 1) / (float)(n - 1);
    for(int j = 0; j < slices; j++){
      float a0 = 6.2831853f * (float)j / (float)slices;
      float a1 = 6.2831853f * (float)(j + 1) / (float)slices;
      float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
      float u0 = (float)j / (float)slices, u1 = (float)(j + 1) / (float)slices;
      push(r0 * c0, y0, r0 * s0, nr * c0, ny, nr * s0, u0, v0);
      push(r0 * c1, y0, r0 * s1, nr * c1, ny, nr * s1, u1, v0);
      push(r1 * c1, y1, r1 * s1, nr * c1, ny, nr * s1, u1, v1);
      push(r0 * c0, y0, r0 * s0, nr * c0, ny, nr * s0, u0, v0);
      push(r1 * c1, y1, r1 * s1, nr * c1, ny, nr * s1, u1, v1);
      push(r1 * c0, y1, r1 * s0, nr * c0, ny, nr * s0, u0, v1);
    }
  }
  for(int e = 0; e < 2; e++){
    float r = prof[e == 0 ? 0 : (n - 1) * 2], y = prof[e == 0 ? 1 : (n - 1) * 2 + 1];
    if(r <= 1e-4f) continue;
    float ny2 = (e == 0) ? -1.0f : 1.0f;
    for(int j = 0; j < slices; j++){
      float a0 = 6.2831853f * (float)j / (float)slices, a1 = 6.2831853f * (float)(j + 1) / (float)slices;
      float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
      push(0, y, 0, 0, ny2, 0, 0.5f, 0.5f);
      if(e == 0){
        push(r * c0, y, r * s0, 0, ny2, 0, 0.5f + c0 * 0.5f, 0.5f + s0 * 0.5f);
        push(r * c1, y, r * s1, 0, ny2, 0, 0.5f + c1 * 0.5f, 0.5f + s1 * 0.5f);
      } else {
        push(r * c1, y, r * s1, 0, ny2, 0, 0.5f + c1 * 0.5f, 0.5f + s1 * 0.5f);
        push(r * c0, y, r * s0, 0, ny2, 0, 0.5f + c0 * 0.5f, 0.5f + s0 * 0.5f);
      }
    }
  }
  if(out.empty()) return false;
  glGenVertexArrays(1, &m.vao);
  glGenBuffers(1, &m.vbo);
  glBindVertexArray(m.vao);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, out.size() * sizeof(float), out.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
  glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
  glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
  glBindVertexArray(0);
  m.count = (int)(out.size() / 8);
  m.height = (maxY > minY) ? (maxY - minY) : 1.0f;
  m.radius = (maxR > 0.01f) ? maxR : 1.0f;
  m.minY = minY;
  m.ok = true;
  return true;
}
