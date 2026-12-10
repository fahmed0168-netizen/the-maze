// The other player, built here rather than shipped in: a human figure generated from primitives at
// startup and skinned on the CPU through the same SkelModel the monsters use.
//
// Why built and not sourced: the repo only takes CC0 assets with the licence recorded per file, and a
// model made in this file has no licence question at all - it is ours by construction. It also keeps
// the download free of another asset and stays inside the hunter's cost: ~1.5k verts, 19 joints.
//
// It is a person, not a creature: upright, human proportions (1.78 m), jacket and trousers in colours
// the hunters never use, a scarf, boots, and the flashlight hand free.
#pragma once
#include "skelmodel.h"
#include <cmath>
#include <cstring>
#include <vector>

namespace humanmodel {

struct HJoint { int parent; float x, y, z; };

// bind pose: standing, arms down, feet on y = 0. Every bind transform is a pure translation, so the
// inverse bind matrix is just a negated offset and the maths stays readable.
static const HJoint kJoints[] = {
  { -1, 0.00f, 0.96f, 0.00f },   // 0 pelvis
  {  0, 0.00f, 1.12f, 0.00f },   // 1 spine
  {  1, 0.00f, 1.30f, 0.00f },   // 2 chest
  {  2, 0.00f, 1.50f, 0.00f },   // 3 neck
  {  3, 0.00f, 1.58f, 0.00f },   // 4 head
  {  2,  0.165f, 1.435f, 0.00f },  // 5 shoulder L
  {  5,  0.225f, 1.390f, 0.00f },  // 6 upper arm L
  {  6,  0.278f, 1.120f, 0.00f },  // 7 forearm L
  {  7,  0.305f, 0.865f, 0.00f },  // 8 hand L
  {  2, -0.165f, 1.435f, 0.00f },  // 9 shoulder R
  {  9, -0.225f, 1.390f, 0.00f },  // 10 upper arm R
  { 10, -0.278f, 1.120f, 0.00f },  // 11 forearm R
  { 11, -0.305f, 0.865f, 0.00f },  // 12 hand R
  {  0,  0.10f, 0.92f, 0.00f },  // 13 thigh L
  { 13,  0.10f, 0.50f, 0.00f },  // 14 shin L
  { 14,  0.10f, 0.08f, 0.00f },  // 15 foot L
  {  0, -0.10f, 0.92f, 0.00f },  // 16 thigh R
  { 16, -0.10f, 0.50f, 0.00f },  // 17 shin R
  { 17, -0.10f, 0.08f, 0.00f },  // 18 foot R
};
static const int kJointCount = (int)(sizeof(kJoints) / sizeof(kJoints[0]));

// palette: nothing here is a hunter colour (they are pale bone and dried red)
static const float kJacket[3]   = { 0.40f, 0.43f, 0.47f };
static const float kTrouser[3]  = { 0.31f, 0.32f, 0.34f };
static const float kSleeve[3]   = { 0.33f, 0.35f, 0.39f };
static const float kPad[3]      = { 0.46f, 0.48f, 0.52f };
static const float kBoot[3]     = { 0.18f, 0.18f, 0.20f };
static const float kGlove[3]    = { 0.22f, 0.23f, 0.25f };
static const float kSkin[3]     = { 0.60f, 0.48f, 0.39f };
static const float kHair[3]     = { 0.15f, 0.12f, 0.10f };
static const float kFace[3]    = { 0.76f, 0.62f, 0.50f };   // a shade above the skull: the face reads at three metres
static const float kScarf[3]    = { 0.56f, 0.23f, 0.17f };
static const float kStrap[3]    = { 0.30f, 0.24f, 0.16f };
static const float kEye[3]      = { 0.06f, 0.06f, 0.07f };
static const float kMouth[3]    = { 0.35f, 0.20f, 0.18f };

struct Builder {
  std::vector<float> pos;      // vertCount * 3
  std::vector<float> nrm;
  std::vector<float> col;
  std::vector<int>   joint;
  std::vector<unsigned int> idx;

  void tri(const float* a, const float* b, const float* c, const float* n, const float* colr){
    int base = (int)(pos.size() / 3);
    const float* vs[3] = { a, b, c };
    for(int i = 0; i < 3; i++){
      pos.push_back(vs[i][0]); pos.push_back(vs[i][1]); pos.push_back(vs[i][2]);
      nrm.push_back(n[0]); nrm.push_back(n[1]); nrm.push_back(n[2]);
      col.push_back(colr[0]); col.push_back(colr[1]); col.push_back(colr[2]);
    }
    idx.push_back((unsigned)base); idx.push_back((unsigned)base + 1); idx.push_back((unsigned)base + 2);
  }
  void quad(const float* a, const float* b, const float* c, const float* d, const float* n, const float* colr){
    tri(a, b, c, n, colr);
    tri(a, c, d, n, colr);
  }
  // a box centred on (cx,cy,cz) with half extents (hx,hy,hz): flat shaded, 24 verts
  void box(float cx, float cy, float cz, float hx, float hy, float hz, const float* colr, float shrinkTop = 1.0f){
    float x0 = cx - hx, x1 = cx + hx, z0 = cz - hz, z1 = cz + hz;
    float y0 = cy - hy, y1 = cy + hy;
    float tx = hx * shrinkTop, tz = hz * shrinkTop;
    const float nx[6][3] = { { 0,0,1 },{ 0,0,-1 },{ 1,0,0 },{ -1,0,0 },{ 0,1,0 },{ 0,-1,0 } };
    float a[3], b[3], c[3], d[3];
    // +z
    a[0]=x0; a[1]=y0; a[2]=z1; b[0]=x1; b[1]=y0; b[2]=z1; c[0]=cx+tx; c[1]=y1; c[2]=cz+tz; d[0]=cx-tx; d[1]=y1; d[2]=cz+tz;
    quad(a,b,c,d,nx[0],colr);
    // -z
    a[0]=x1; a[1]=y0; a[2]=z0; b[0]=x0; b[1]=y0; b[2]=z0; c[0]=cx-tx; c[1]=y1; c[2]=cz-tz; d[0]=cx+tx; d[1]=y1; d[2]=cz-tz;
    quad(a,b,c,d,nx[1],colr);
    // +x
    a[0]=x1; a[1]=y0; a[2]=z1; b[0]=x1; b[1]=y0; b[2]=z0; c[0]=cx+tx; c[1]=y1; c[2]=cz-tz; d[0]=cx+tx; d[1]=y1; d[2]=cz+tz;
    quad(a,b,c,d,nx[2],colr);
    // -x
    a[0]=x0; a[1]=y0; a[2]=z0; b[0]=x0; b[1]=y0; b[2]=z1; c[0]=cx-tx; c[1]=y1; c[2]=cz+tz; d[0]=cx-tx; d[1]=y1; d[2]=cz-tz;
    quad(a,b,c,d,nx[3],colr);
    // top and bottom
    a[0]=cx-tx; a[1]=y1; a[2]=cz+tz; b[0]=cx+tx; b[1]=y1; b[2]=cz+tz; c[0]=cx+tx; c[1]=y1; c[2]=cz-tz; d[0]=cx-tx; d[1]=y1; d[2]=cz-tz;
    quad(a,b,c,d,nx[4],colr);
    a[0]=x0; a[1]=y0; a[2]=z0; b[0]=x1; b[1]=y0; b[2]=z0; c[0]=x1; c[1]=y0; c[2]=z1; d[0]=x0; d[1]=y0; d[2]=z1;
    quad(a,b,c,d,nx[5],colr);
  }
  // a tapered 8-sided tube from p0 to p1; rounded enough at this size, cheap enough for the CPU skin
  void tube(const float* p0, const float* p1, float r0, float r1, const float* colr, int sides = 8){
    float ax[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
    float len = std::sqrt(ax[0]*ax[0] + ax[1]*ax[1] + ax[2]*ax[2]);
    if(len < 1e-5f) return;
    for(int i = 0; i < 3; i++) ax[i] /= len;
    // any vector not parallel to the axis gives the first ring direction
    float up[3] = { 0.0f, 1.0f, 0.0f };
    if(std::fabs(ax[1]) > 0.95f){ up[0] = 1.0f; up[1] = 0.0f; up[2] = 0.0f; }
    float s[3] = { ax[1]*up[2] - ax[2]*up[1], ax[2]*up[0] - ax[0]*up[2], ax[0]*up[1] - ax[1]*up[0] };
    float sl = std::sqrt(s[0]*s[0] + s[1]*s[1] + s[2]*s[2]);
    for(int i = 0; i < 3; i++) s[i] /= sl;
    float t[3] = { ax[1]*s[2] - ax[2]*s[1], ax[2]*s[0] - ax[0]*s[2], ax[0]*s[1] - ax[1]*s[0] };
    // both rings are built in full before any quad is emitted: reading a corner that has not been
    // pushed yet was how a limb turned into a spray of spikes
    std::vector<float> ring0((size_t)sides * 3), ring1((size_t)sides * 3), dirs((size_t)sides * 3);
    for(int i = 0; i < sides; i++){
      float ang = 6.2831853f * (float)i / (float)sides;
      float cs = std::cos(ang), sn = std::sin(ang);
      float d[3] = { s[0]*cs + t[0]*sn, s[1]*cs + t[1]*sn, s[2]*cs + t[2]*sn };
      for(int k = 0; k < 3; k++) dirs[(size_t)i * 3 + k] = d[k];
      ring0[(size_t)i * 3 + 0] = p0[0] + d[0] * r0;
      ring0[(size_t)i * 3 + 1] = p0[1] + d[1] * r0;
      ring0[(size_t)i * 3 + 2] = p0[2] + d[2] * r0;
      ring1[(size_t)i * 3 + 0] = p1[0] + d[0] * r1;
      ring1[(size_t)i * 3 + 1] = p1[1] + d[1] * r1;
      ring1[(size_t)i * 3 + 2] = p1[2] + d[2] * r1;
    }
    for(int i = 0; i < sides; i++){
      int j = (i + 1) % sides;
      const float* a = &ring0[(size_t)i * 3];
      const float* b = &ring1[(size_t)i * 3];
      const float* c = &ring1[(size_t)j * 3];
      const float* e = &ring0[(size_t)j * 3];
      float n[3] = { dirs[(size_t)i*3] + dirs[(size_t)j*3], dirs[(size_t)i*3+1] + dirs[(size_t)j*3+1], dirs[(size_t)i*3+2] + dirs[(size_t)j*3+2] };
      float nl = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
      if(nl > 1e-6f){ n[0] /= nl; n[1] /= nl; n[2] /= nl; }
      quad(a, b, c, e, n, colr);
    }
  }
};

// ---- small 4x4 helpers, column major like the rest of the game (m[col*4 + row]) ----
static void matIdent(float* m){ for(int i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f; }
static void matMul(const float* a, const float* b, float* out){
  for(int c = 0; c < 4; c++)
    for(int r = 0; r < 4; r++){
      float s = 0;
      for(int k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
      out[c * 4 + r] = s;
    }
}
static void matT(float x, float y, float z, float* m){ matIdent(m); m[12] = x; m[13] = y; m[14] = z; }
static void matRx(float a, float* m){
  matIdent(m); float c = std::cos(a), s = std::sin(a);
  m[5] = c; m[6] = s; m[9] = -s; m[10] = c;
}
static void matRy(float a, float* m){
  matIdent(m); float c = std::cos(a), s = std::sin(a);
  m[0] = c; m[2] = -s; m[8] = s; m[10] = c;
}
static void matRz(float a, float* m){
  matIdent(m); float c = std::cos(a), s = std::sin(a);
  m[0] = c; m[1] = s; m[4] = -s; m[5] = c;
}

// local pose for one joint at one frame: rotations about its own bind origin
static void jointLocal(int j, int clip, float t, float* out){
  matIdent(out);
  const float k = 3.14159265f / 180.0f;
  if(clip == 0){
    // idle: breathing, a slow weight shift, hands hanging
    float b = std::sin(t * 6.2831853f * 0.42f);
    if(j == 1){ matRx(b * 1.6f * k, out); }
    else if(j == 2){ matRx(b * 2.2f * k, out); }
    else if(j == 3){ matRx(-b * 1.4f * k, out); }
    else if(j == 4){ matRx(b * 1.0f * k, out); }
    else if(j == 6 || j == 10){ matRz((j == 6 ? 1.0f : -1.0f) * (3.0f + b * 1.2f) * k, out); }
    else if(j == 7 || j == 11){ matRx((6.0f + b * 2.0f) * k, out); }
    else if(j == 0){ matRy(b * 0.8f * k, out); }
  } else {
    // walk: the same cycle the hunters use, human timing. clip 1 is a walk, clip 2 a longer stride.
    float stride = (clip == 2) ? 34.0f : 26.0f;
    float armSw  = (clip == 2) ? 26.0f : 20.0f;
    float p = t * 6.2831853f;
    float sp = std::sin(p), cp = std::cos(p);
    if(j == 13){ matRx(sp * stride * k, out); }            // thigh L
    else if(j == 16){ matRx(-sp * stride * k, out); }      // thigh R
    else if(j == 14){ matRx(std::max(0.0f, -sp) * stride * 1.35f * k, out); }   // shin L
    else if(j == 17){ matRx(std::max(0.0f, sp) * stride * 1.35f * k, out); }    // shin R
    else if(j == 15){ matRx(-std::max(0.0f, -sp) * 12.0f * k, out); }
    else if(j == 18){ matRx(-std::max(0.0f, sp) * 12.0f * k, out); }
    else if(j == 6){ matRx(-sp * armSw * k, out); }
    else if(j == 10){ matRx(sp * armSw * k, out); }
    else if(j == 7 || j == 11){ matRx((12.0f + std::fabs(sp) * 10.0f) * k, out); }
    else if(j == 0){
      float bob = -std::fabs(cp) * 0.022f;
      matT(0.0f, bob, 0.0f, out);
      float roll[16]; matRz(sp * 2.5f * k, roll);
      float tmp[16]; matMul(out, roll, tmp); std::memcpy(out, tmp, sizeof tmp);
    }
    else if(j == 2){ matRz(-sp * 4.0f * k, out); }
    else if(j == 1){ matRx(3.0f * k, out); }
  }
}

// world transform of every joint for one frame, then the skin matrix M = W * inverse(bind)
static void buildFrame(int clip, float t, float* mats){
  float world[64 * 16];
  for(int j = 0; j < kJointCount; j++){
    float local[16], rot[16], off[16], acc[16];
    jointLocal(j, clip, t, rot);
    const HJoint& hj = kJoints[j];
    if(hj.parent < 0){
      matT(hj.x, hj.y, hj.z, off);
      matMul(off, rot, local);
      std::memcpy(world + j * 16, local, sizeof local);
    } else {
      const HJoint& hp = kJoints[hj.parent];
      matT(hj.x - hp.x, hj.y - hp.y, hj.z - hp.z, off);
      matMul(off, rot, acc);
      matMul(world + hj.parent * 16, acc, local);
      std::memcpy(world + j * 16, local, sizeof local);
    }
    // inverse bind is the negated bind offset, so M = W * T(-bind)
    float inv[16], m[16];
    matT(-hj.x, -hj.y, -hj.z, inv);
    matMul(world + j * 16, inv, m);
    std::memcpy(mats + j * 16, m, sizeof m);
  }
}

} // namespace humanmodel

// Build the model into an SkelModel, with the GPU buffers skelSkin writes into.
static bool humanBuild(SkelModel& m){
  using namespace humanmodel;
  Builder b;

  // every primitive records the joint it is rigidly bound to: begin()/end() keep the two arrays in step
  auto begin = [&](){ return (int)(b.pos.size() / 3); };
  auto end = [&](int joint, int from){
    int n = (int)(b.pos.size() / 3);
    for(int v = from; v < n; v++) b.joint.push_back(joint);
  };

  // torso: hips, belly, chest, with a jacket that flares a little at the shoulders
  int s0 = begin();
  b.box(0.0f, 0.975f, 0.0f, 0.132f, 0.070f, 0.096f, kTrouser, 0.94f);   // hips, a touch narrower at the belt
  b.box(0.0f, 1.045f, 0.0f, 0.126f, 0.018f, 0.094f, kStrap);             // belt
  b.box(0.0f, 1.145f, 0.0f, 0.118f, 0.082f, 0.090f, kJacket, 1.08f);     // waist, flaring up into the chest
  end(0, s0);
  s0 = begin();
  b.box(0.0f, 1.318f, 0.0f, 0.130f, 0.108f, 0.094f, kJacket, 1.10f);     // chest: wider at the shoulders, up to the collar
  end(1, s0);
  // jacket collar and the scarf that makes him readable at a distance
  s0 = begin();
  b.box(0.0f, 1.408f, 0.0f, 0.116f, 0.020f, 0.090f, kScarf);
  b.box(0.0f, 1.432f, 0.0f, 0.100f, 0.016f, 0.082f, kJacket, 0.80f);     // collar
  end(2, s0);
  s0 = begin();
  b.box(0.0f, 1.470f, 0.0f, 0.048f, 0.040f, 0.048f, kSkin);              // neck
  end(3, s0);
  s0 = begin();
  b.box(0.0f, 1.648f, 0.0f, 0.068f, 0.062f, 0.072f, kSkin, 0.96f);      // skull
  b.box(0.0f, 1.588f, 0.004f, 0.052f, 0.026f, 0.062f, kSkin, 1.06f);     // jaw, narrower than the skull
  b.box(0.0f, 1.706f, 0.002f, 0.072f, 0.026f, 0.076f, kHair, 0.92f);     // hair on top
  b.box(0.0f, 1.646f, -0.064f, 0.070f, 0.070f, 0.016f, kHair);           // back of the head
  b.box(0.0f, 1.690f, 0.066f, 0.070f, 0.014f, 0.012f, kHair);            // fringe over the brow
  b.box(0.0f, 1.628f, 0.0705f, 0.062f, 0.050f, 0.005f, kFace);          // face plane: catches light so the head is not a dark box
  b.box(0.024f, 1.652f, 0.070f, 0.011f, 0.008f, 0.006f, kEye);           // eyes
  b.box(-0.024f, 1.652f, 0.070f, 0.011f, 0.008f, 0.006f, kEye);
  b.box(0.0f, 1.620f, 0.072f, 0.013f, 0.012f, 0.010f, kSkin);            // nose
  b.box(0.0f, 1.586f, 0.066f, 0.018f, 0.006f, 0.006f, kMouth);           // mouth
  end(4, s0);

  // shoulders and arms
  const float shL[3] = { 0.175f, 1.432f, 0.0f }, elL[3] = { 0.278f, 1.12f, 0.0f }, wrL[3] = { 0.305f, 0.885f, 0.0f };
  const float shR[3] = { -0.175f, 1.432f, 0.0f }, elR[3] = { -0.278f, 1.12f, 0.0f }, wrR[3] = { -0.305f, 0.885f, 0.0f };
  s0 = begin(); b.box(0.150f, 1.410f, 0.0f, 0.070f, 0.052f, 0.058f, kPad, 0.86f); end(5, s0);
  s0 = begin(); b.tube(shL, elL, 0.055f, 0.045f, kSleeve); end(6, s0);
  s0 = begin(); b.tube(elL, wrL, 0.045f, 0.038f, kSleeve); end(7, s0);
  s0 = begin(); b.box(0.308f, 0.828f, 0.005f, 0.034f, 0.048f, 0.030f, kGlove, 1.06f); end(8, s0);
  s0 = begin(); b.box(-0.150f, 1.410f, 0.0f, 0.070f, 0.052f, 0.058f, kPad, 0.86f); end(9, s0);
  s0 = begin(); b.tube(shR, elR, 0.055f, 0.045f, kSleeve); end(10, s0);
  s0 = begin(); b.tube(elR, wrR, 0.045f, 0.038f, kSleeve); end(11, s0);
  s0 = begin(); b.box(-0.308f, 0.828f, 0.005f, 0.034f, 0.048f, 0.030f, kGlove, 1.06f); end(12, s0);

  // legs: thigh, shin, boot
  const float hipL[3] = { 0.10f, 0.90f, 0.0f }, kneeL[3] = { 0.10f, 0.50f, 0.0f }, ankL[3] = { 0.10f, 0.10f, 0.0f };
  const float hipR[3] = { -0.10f, 0.90f, 0.0f }, kneeR[3] = { -0.10f, 0.50f, 0.0f }, ankR[3] = { -0.10f, 0.10f, 0.0f };
  s0 = begin(); b.tube(hipL, kneeL, 0.078f, 0.060f, kTrouser); end(13, s0);
  s0 = begin(); b.tube(kneeL, ankL, 0.060f, 0.048f, kTrouser); b.box(0.10f, 0.50f, 0.012f, 0.052f, 0.045f, 0.050f, kTrouser); end(14, s0);
  s0 = begin(); b.box(0.10f, 0.045f, 0.030f, 0.058f, 0.045f, 0.108f, kBoot); end(15, s0);
  s0 = begin(); b.tube(hipR, kneeR, 0.078f, 0.060f, kTrouser); end(16, s0);
  s0 = begin(); b.tube(kneeR, ankR, 0.060f, 0.048f, kTrouser); b.box(-0.10f, 0.50f, 0.012f, 0.052f, 0.045f, 0.050f, kTrouser); end(17, s0);
  s0 = begin(); b.box(-0.10f, 0.045f, 0.030f, 0.058f, 0.045f, 0.108f, kBoot); end(18, s0);

  // a shoulder strap, so the silhouette is not a bare mannequin
  s0 = begin();
  b.box(0.045f, 1.30f, 0.104f, 0.030f, 0.135f, 0.020f, kStrap);
  end(2, s0);

  fprintf(stderr, "[human] arrays pos=%d nrm=%d col=%d joint=%d\n", (int)b.pos.size(), (int)b.nrm.size(), (int)b.col.size(), (int)b.joint.size());
  const int vertCount = (int)(b.pos.size() / 3);
  if(vertCount < 8 || b.idx.empty()) return false;

  // ---- fill the SkelModel the same way skelLoad would ----
  m.jointCount = kJointCount;
  m.vertCount = vertCount;
  m.indexCount = (int)b.idx.size();
  m.fps = 24;
  m.animCount = 3;
  const char* names[3] = { "Idle1", "Walk1", "Walk2" };
  const int frames[3] = { 48, 24, 18 };
  for(int i = 0; i < 3; i++){
    std::memset(m.anims[i].name, 0, sizeof m.anims[i].name);
    std::strncpy(m.anims[i].name, names[i], 31);
    m.anims[i].frames = frames[i];
    m.anims[i].offset = 0;
  }
  int total = 0;
  // offsets are in floats, matching what skelLoad writes, so one reader serves both
  for(int i = 0; i < 3; i++){ m.anims[i].offset = total; total += frames[i] * m.jointCount * 16; }

  m.bindMats.assign((size_t)m.jointCount * 16, 0.0f);
  for(int j = 0; j < m.jointCount; j++) humanmodel::matT(humanmodel::kJoints[j].x, humanmodel::kJoints[j].y, humanmodel::kJoints[j].z, &m.bindMats[(size_t)j * 16]);

  m.animMats.assign((size_t)total, 0.0f);
  for(int a = 0; a < 3; a++)
    for(int f = 0; f < frames[a]; f++)
      humanmodel::buildFrame(a, (float)f / (float)frames[a], &m.animMats[(size_t)m.anims[a].offset + (size_t)f * (size_t)m.jointCount * 16]);

  {
    float mx = 0.0f; int bad = 0;
    for(size_t i = 0; i < m.animMats.size(); i++){
      float a = std::fabs(m.animMats[i]);
      if(!(a == a) || a > 1e6f){ bad++; }
      if(a > mx) mx = a;
    }
    fprintf(stderr, "[human] animMats floats=%d maxabs=%.3f bad=%d\n", (int)m.animMats.size(), mx, bad);
  }
  m.orig.assign((size_t)vertCount * 11, 0.0f);
  m.jw.assign((size_t)vertCount * 8, 0);
  for(int v = 0; v < vertCount; v++){
    float* o = &m.orig[(size_t)v * 11];
    o[0] = b.pos[v * 3 + 0]; o[1] = b.pos[v * 3 + 1]; o[2] = b.pos[v * 3 + 2];
    o[3] = b.nrm[v * 3 + 0]; o[4] = b.nrm[v * 3 + 1]; o[5] = b.nrm[v * 3 + 2];
    o[6] = 0.0f; o[7] = 0.0f;
    o[8] = b.col[v * 3 + 0]; o[9] = b.col[v * 3 + 1]; o[10] = b.col[v * 3 + 2];
    unsigned char* j = &m.jw[(size_t)v * 8];
    int ji = b.joint[v];
    if(ji < 0 || ji >= m.jointCount) ji = 0;
    j[0] = (unsigned char)ji; j[1] = 0; j[2] = 0; j[3] = 0;
    j[4] = 255; j[5] = 0; j[6] = 0; j[7] = 0;
  }
  m.vidx = b.idx;
  m.buf = m.orig;
  m.minY = 0.0f;
  m.height = 1.78f;

  glGenVertexArrays(1, &m.vao);
  glGenBuffers(1, &m.vbo);
  glGenBuffers(1, &m.ibo);
  glBindVertexArray(m.vao);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m.buf.size() * sizeof(float)), m.buf.data(), GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
#ifdef MAZE_GLES2
  {
    unsigned int maxIdx = 0;
    for(size_t i = 0; i < m.vidx.size(); i++) if(m.vidx[i] > maxIdx) maxIdx = m.vidx[i];
    if(maxIdx < 65535u){
      std::vector<unsigned short> i16(m.vidx.size());
      for(size_t i = 0; i < m.vidx.size(); i++) i16[i] = (unsigned short)m.vidx[i];
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(i16.size() * sizeof(unsigned short)), i16.data(), GL_STATIC_DRAW);
      m.idx16 = true;
    } else {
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
  {
    float mnx=1e9f,mny=1e9f,mnz=1e9f,mxx=-1e9f,mxy=-1e9f,mxz=-1e9f;
    for(int v = 0; v < m.vertCount; v++){ const float* q = &m.orig[(size_t)v*11];
      if(q[0]<mnx)mnx=q[0]; if(q[1]<mny)mny=q[1]; if(q[2]<mnz)mnz=q[2];
      if(q[0]>mxx)mxx=q[0]; if(q[1]>mxy)mxy=q[1]; if(q[2]>mxz)mxz=q[2]; }
    fprintf(stderr, "[human] bind bbox x=%.2f..%.2f y=%.2f..%.2f z=%.2f..%.2f\n", mnx,mxx,mny,mxy,mnz,mxz);
    int badj = 0;
    for(int v = 0; v < m.vertCount; v++){ int ji = m.jw[(size_t)v*8]; if(ji < 0 || ji >= m.jointCount) badj++; }
    fprintf(stderr, "[human] bad joint index verts=%d jw=%d\n", badj, (int)m.jw.size());
    int shown = 0;
    for(int v = 0; v < m.vertCount && shown < 6; v++){
      const float* q = &m.orig[(size_t)v*11];
      if(std::fabs(q[2]) > 0.4f){ fprintf(stderr, "[human] odd vert %d pos=%.3f,%.3f,%.3f joint=%d\n", v, q[0], q[1], q[2], (int)m.jw[(size_t)v*8]); shown++; }
    }
  }
  fprintf(stderr, "[human] built verts=%d tris=%d joints=%d anims=%d height=%.2f\n",
          m.vertCount, m.indexCount / 3, m.jointCount, m.animCount, m.height);
  return true;
}
