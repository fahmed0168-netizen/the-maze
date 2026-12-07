// THE MAZE - native C++/OpenGL 3.3 rebuild of the browser game.
// Stage A: maze generation, chunked wall meshes with frustum + grid occlusion culling,
// torch-lit floor and walls, procedural night sky, first-person movement.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>
#include <string>

struct Vec2 { float x = 0, y = 0; };
struct Vec3 {
  float x = 0, y = 0, z = 0;
  Vec3() {}
  Vec3(float X, float Y, float Z) : x(X), y(Y), z(Z) {}
  Vec3 operator+(const Vec3& o) const { return Vec3(x + o.x, y + o.y, z + o.z); }
  Vec3 operator-(const Vec3& o) const { return Vec3(x - o.x, y - o.y, z - o.z); }
  Vec3 operator*(float s) const { return Vec3(x * s, y * s, z * s); }
  Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
  float length() const { return std::sqrt(x * x + y * y + z * z); }
  Vec3 norm() const { float l = length(); return l > 1e-6f ? Vec3(x / l, y / l, z / l) : Vec3(); }
};
static inline float dot(const Vec3& a, const Vec3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 cross(const Vec3& a, const Vec3& b){ return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float clampf(float v, float a, float b){ return v < a ? a : (v > b ? b : v); }

struct Mat4 {
  float m[16];
  Mat4(){ for(int i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f; }
  static Mat4 perspective(float fovyDeg, float aspect, float zn, float zf){
    Mat4 r; float f = 1.0f / std::tan(fovyDeg * 3.14159265f / 360.0f);
    for(int i = 0; i < 16; i++) r.m[i] = 0;
    r.m[0] = f / aspect; r.m[5] = f; r.m[10] = (zf + zn) / (zn - zf); r.m[11] = -1.0f;
    r.m[14] = (2 * zf * zn) / (zn - zf);
    return r;
  }
  static Mat4 lookAt(const Vec3& eye, const Vec3& center, const Vec3& up){
    Vec3 f = (center - eye).norm(), s = cross(f, up).norm(), u = cross(s, f);
    Mat4 r;
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z; r.m[12] = -dot(s, eye);
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z; r.m[13] = -dot(u, eye);
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z; r.m[14] = dot(f, eye);
    r.m[3] = 0; r.m[7] = 0; r.m[11] = 0; r.m[15] = 1;
    return r;
  }
  Mat4 operator*(const Mat4& o) const {
    Mat4 r;
    for(int c = 0; c < 4; c++)
      for(int rw = 0; rw < 4; rw++){
        float s = 0;
        for(int k = 0; k < 4; k++) s += m[k * 4 + rw] * o.m[c * 4 + k];
        r.m[c * 4 + rw] = s;
      }
    return r;
  }
};

struct Frustum {
  float p[6][4];
  void fromMatrix(const Mat4& mm){
    const float* m = mm.m;
    float rows[4][4];
    for(int r = 0; r < 4; r++) for(int c = 0; c < 4; c++) rows[r][c] = m[c * 4 + r];
    for(int i = 0; i < 3; i++){
      p[i * 2 + 0][0] = rows[3][0] + rows[i][0];
      p[i * 2 + 0][1] = rows[3][1] + rows[i][1];
      p[i * 2 + 0][2] = rows[3][2] + rows[i][2];
      p[i * 2 + 0][3] = rows[3][3] + rows[i][3];
      p[i * 2 + 1][0] = rows[3][0] - rows[i][0];
      p[i * 2 + 1][1] = rows[3][1] - rows[i][1];
      p[i * 2 + 1][2] = rows[3][2] - rows[i][2];
      p[i * 2 + 1][3] = rows[3][3] - rows[i][3];
    }
  }
  bool boxVisible(float cx, float cy, float cz, float hx, float hy, float hz) const {
    for(int i = 0; i < 6; i++){
      const float* q = p[i];
      float d = q[0] * cx + q[1] * cy + q[2] * cz + q[3];
      float r = hx * std::fabs(q[0]) + hy * std::fabs(q[1]) + hz * std::fabs(q[2]);
      if(d + r < 0) return false;
    }
    return true;
  }
};
