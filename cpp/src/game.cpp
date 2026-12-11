// THE MAZE - native rebuild. Stage A: maze, world, torch lighting, night sky, movement,
// chunked frustum + grid occlusion culling, minimal menu and HUD.
#include "crashlog.h"
#include "platform.h"
#include "math3d.h"
#include "ui.h"
#ifdef MAZE_GLES2
#include "mobileui.h"
#endif
#include "cutscene.h"
#ifndef MAZE_GLES2
#include "update.h"
#endif
#include <chrono>
#include "audio.h"
#include "objmodel.h"
#include "skelmodel.h"
#include "humanmodel.h"
#include "settings.h"
#include "stb_image.h"
#include "net.h"
#include <glad/gl.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>
#include <ctime>
#include <cstdlib>

static const float CELL = 3.0f;
#ifdef NO_EYE_CLEAR
static const float EYE_CLEAR = 0.0f;     // the pre-fix cap, kept only to shoot the before picture
#else
static const float EYE_CLEAR = 0.18f;    // metres the leaned eye must stay clear of any wall face
#endif
static const float WALL_H = 3.4f;
static const int MW = 81, MH = 81;
static const float PLAYER_R = 0.42f;
// key codes match GLFW's (letters are ASCII); the game never includes GLFW itself
enum { KEY_A=65, KEY_D=68, KEY_F=70, KEY_S=83, KEY_W=87, KEY_Q=81, KEY_E=69,
       KEY_M=77, KEY_C=67, KEY_1=49, KEY_2=50, KEY_3=51, KEY_4=52, KEY_TAB=258, KEY_SPACE=32, KEY_ESC=256, KEY_ENTER=257, KEY_RIGHT=262, KEY_LEFT=263, KEY_DOWN=264, KEY_UP=265, KEY_LSHIFT=340,
       KEY_R=82, KEY_F1=290, KEY_F11=300, KEY_LALT=342,
       KEY_V=86, KEY_BACKSPACE=259, KEY_DELETE=261, KEY_LCTRL=341, KEY_U=85 };

struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(seed ? seed : 12345u) {}
  uint32_t nextu(){ s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float next(){ return (nextu() & 0xFFFFFF) / 16777215.0f; }
  int range(int a, int b){ return a + (int)(next() * (b - a + 1)); }
};

struct Maze {
  int W = MW, H = MH;
  std::vector<uint8_t> grid;      // 1 = wall, 0 = floor
  int spawnX = 1, spawnZ = 1, exitX = 1, exitZ = 1;
  std::vector<int> keyCells, monsterCells, ventCells, batteryCells;
  struct Room { int x, z, w, h; };
  std::vector<Room> rooms;        // open halls carved into the layout
  int idx(int x, int z) const { return z * W + x; }
  bool isWall(int x, int z) const { return x < 0 || z < 0 || x >= W || z >= H || grid[idx(x, z)] == 1; }
};


// shape of a generated maze: dead ends, junctions, how much of it loops, and how long the straights are
struct MazeStats { int deadEnds = 0, junctions = 0, cycles = 0, cells = 0, plazas = 0, maxRun = 0;
                   int rooms = 0, roomCells = 0, minSide = 0, maxSide = 0; float avgRun = 0; };
static MazeStats mazeStats(const Maze& m){
  MazeStats st;
  int edges = 0;
  std::vector<int> runEnd;
  for(int z = 1; z < m.H - 1; z++)
    for(int x = 1; x < m.W - 1; x++){
      if(m.grid[m.idx(x, z)] != 0) continue;
      st.cells++;
      int open = 0;
      if(!m.isWall(x + 1, z)){ open++; edges++; }
      if(!m.isWall(x - 1, z)){ open++; edges++; }
      if(!m.isWall(x, z + 1)){ open++; edges++; }
      if(!m.isWall(x, z - 1)){ open++; edges++; }
      if(open == 1) st.deadEnds++;
      if(open >= 3) st.junctions++;
      if(open == 4) st.plazas++;
    }
  st.cycles = edges / 2 - st.cells + 1;
  st.rooms = (int)m.rooms.size();
  for(const auto& r : m.rooms){
    st.roomCells += r.w * r.h;
    int lo = std::min(r.w, r.h), hi = std::max(r.w, r.h);
    if(st.minSide == 0 || lo < st.minSide) st.minSide = lo;
    if(hi > st.maxSide) st.maxSide = hi;
  }
  // longest straight corridor: a run of floor cells in one line with walls on both sides
  int total = 0, runs = 0;
  for(int pass = 0; pass < 2; pass++){
    int outer = pass == 0 ? m.H : m.W, inner = pass == 0 ? m.W : m.H;
    for(int a = 1; a < outer - 1; a++){
      int run = 0;
      for(int b = 1; b < inner - 1; b++){
        int x = pass == 0 ? b : a, z = pass == 0 ? a : b;
        bool floor = m.grid[m.idx(x, z)] == 0;
        bool walled = pass == 0 ? (m.isWall(x, z - 1) && m.isWall(x, z + 1))
                                : (m.isWall(x - 1, z) && m.isWall(x + 1, z));
        if(floor && walled){ run++; }
        else {
          if(run > 0){ total += run; runs++; if(run > st.maxRun) st.maxRun = run; }
          run = 0;
        }
      }
      if(run > 0){ total += run; runs++; if(run > st.maxRun) st.maxRun = run; }
    }
  }
  st.avgRun = runs ? (float)total / (float)runs : 0.0f;
  return st;
}

static float BRAID_P = 0.12f, STUB_P = 0.0f, SIDE_P = 0.0f;   // STUB_P makes one-cell alcoves, i.e. dead ends
static void generateMaze(Maze& m, uint32_t seed){
  Rng rng(seed);
  m.W = MW; m.H = MH;
  m.grid.assign((size_t)m.W * m.H, 1);
  // randomized Prim on odd cells: grows many short branches instead of one long snake
  m.grid[m.idx(1, 1)] = 0;
  std::vector<int> frontier;          // packed (cellIndex * 4 + dir)
  std::vector<int> visited((size_t)m.W * m.H, 0);
  visited[m.idx(1, 1)] = 1;
  const int dx[4] = { 2, -2, 0, 0 }, dz[4] = { 0, 0, 2, -2 };
  for(int d = 0; d < 4; d++) frontier.push_back(m.idx(1, 1) * 4 + d);
  while(!frontier.empty()){
    int pick = rng.range(0, (int)frontier.size() - 1);
    int item = frontier[pick];
    frontier[pick] = frontier.back(); frontier.pop_back();
    int cur = item / 4, d = item % 4;
    int cx = cur % m.W, cz = cur / m.W;
    int nx = cx + dx[d], nz = cz + dz[d];
    if(nx < 1 || nz < 1 || nx > m.W - 2 || nz > m.H - 2) continue;
    if(visited[m.idx(nx, nz)]) continue;
    m.grid[m.idx((cx + nx) / 2, (cz + nz) / 2)] = 0;
    m.grid[m.idx(nx, nz)] = 0;
    visited[m.idx(nx, nz)] = 1;
    for(int e = 0; e < 4; e++) frontier.push_back(m.idx(nx, nz) * 4 + e);
  }
  // 1) light braid: only open walls that sit between two parallel corridors, so the maze gets
  //    loops without turning into open plazas. Plazas are what flatten the branching.
  for(int z = 1; z < m.H - 1; z++)
    for(int x = 1; x < m.W - 1; x++){
      if(m.grid[m.idx(x, z)] != 1) continue;
      bool vertical = !m.isWall(x - 1, z) && !m.isWall(x + 1, z) && m.isWall(x, z - 1) && m.isWall(x, z + 1);
      bool horizontal = !m.isWall(x, z - 1) && !m.isWall(x, z + 1) && m.isWall(x - 1, z) && m.isWall(x + 1, z);
      if((vertical || horizontal) && rng.next() < BRAID_P) m.grid[m.idx(x, z)] = 0;
    }
  // 2) extra branches: open a wall that dead-ends into a corridor, so every corridor gets more
  //    side passages. Only removes walls, so the maze stays connected.
  if(STUB_P > 0){
    for(int z = 1; z < m.H - 1; z++)
      for(int x = 1; x < m.W - 1; x++){
        if(m.grid[m.idx(x, z)] != 1) continue;
        int floors = 0;
        if(!m.isWall(x - 1, z)) floors++;
        if(!m.isWall(x + 1, z)) floors++;
        if(!m.isWall(x, z - 1)) floors++;
        if(!m.isWall(x, z + 1)) floors++;
        if(floors == 1 && rng.next() < STUB_P) m.grid[m.idx(x, z)] = 0;
      }
  }
  // 3) open rooms: rectangular halls carved straight through the walls. Carving only removes
  //    walls, so every room stays connected to the maze through the passages that already
  //    crossed its outline.
  m.rooms.clear();
  {
    int area = m.W * m.H;
    int want = std::max(4, area / 450);          // roughly one hall per 450 cells
    if(want > 20) want = 20;
    for(int tries = 0; tries < 400 && (int)m.rooms.size() < want; tries++){
      int rw = rng.range(4, 9), rh = rng.range(4, 9);
      if(m.W - 4 - rw < 2 || m.H - 4 - rh < 2) break;
      int rx = rng.range(2, m.W - 2 - rw), rz = rng.range(2, m.H - 2 - rh);
      bool clash = false;
      for(const auto& o : m.rooms){
        if(rx - 1 < o.x + o.w + 1 && rx + rw + 1 > o.x - 1 && rz - 1 < o.z + o.h + 1 && rz + rh + 1 > o.z - 1){ clash = true; break; }
      }
      if(clash) continue;
      if(rx <= 3 && rz <= 3) continue;           // leave the spawn corner alone
      for(int z = rz; z < rz + rh; z++)
        for(int x = rx; x < rx + rw; x++) m.grid[m.idx(x, z)] = 0;
      m.rooms.push_back(Maze::Room{rx, rz, rw, rh});
    }
  }
  // 4) no dead ends: every cell with a single open side gets a wall knocked out. A wall cell that
  //    would itself become a stub (only one open side) is skipped in favour of one that turns the
  //    branch into a loop, and the pass repeats until nothing is left to fix.
  for(int pass = 0; pass < 12; pass++){
    int fixed = 0;
    for(int z = 1; z < m.H - 1; z++)
      for(int x = 1; x < m.W - 1; x++){
        if(m.grid[m.idx(x, z)] != 0) continue;
        int open = 0;
        if(!m.isWall(x + 1, z)) open++;
        if(!m.isWall(x - 1, z)) open++;
        if(!m.isWall(x, z + 1)) open++;
        if(!m.isWall(x, z - 1)) open++;
        if(open != 1) continue;
        int order[4] = { 0, 1, 2, 3 };
        for(int i = 3; i > 0; i--) std::swap(order[i], order[rng.range(0, i)]);
        int bestW = -1, bestZ = -1, bestScore = -1;
        for(int k = 0; k < 4; k++){
          int dx = (order[k] == 0) - (order[k] == 1), dz = (order[k] == 2) - (order[k] == 3);
          int wx = x + dx, wz = z + dz;
          if(wx < 1 || wz < 1 || wx > m.W - 2 || wz > m.H - 2) continue;
          if(m.grid[m.idx(wx, wz)] != 1) continue;
          // how open would that wall cell be afterwards? 2 or more means a passage, not a stub
          int nOpen = 0;
          if(!m.isWall(wx + 1, wz)) nOpen++;
          if(!m.isWall(wx - 1, wz)) nOpen++;
          if(!m.isWall(wx, wz + 1)) nOpen++;
          if(!m.isWall(wx, wz - 1)) nOpen++;
          int bx = x + 2 * dx, bz = z + 2 * dz;
          bool beyond = (bx >= 1 && bz >= 1 && bx <= m.W - 2 && bz <= m.H - 2 && m.grid[m.idx(bx, bz)] == 0);
          int score = nOpen + (beyond ? 4 : 0);
          if(score > bestScore){ bestScore = score; bestW = wx; bestZ = wz; }
        }
        if(bestW < 0) continue;
        m.grid[m.idx(bestW, bestZ)] = 0;
        fixed++;
      }
    if(!fixed) break;
  }
  // spawn in the first open cell, exit far away by BFS distance
  m.spawnX = 1; m.spawnZ = 1;
  std::vector<int> dist((size_t)m.W * m.H, -1);
  std::vector<int> q; q.push_back(m.idx(1, 1)); dist[m.idx(1, 1)] = 0;
  for(size_t i = 0; i < q.size(); i++){
    int cur = q[i], cx = cur % m.W, cz = cur / m.W;
    const int ox[4] = { 1, -1, 0, 0 }, oz[4] = { 0, 0, 1, -1 };
    for(int d = 0; d < 4; d++){
      int nx = cx + ox[d], nz = cz + oz[d];
      if(m.isWall(nx, nz)) continue;
      if(dist[m.idx(nx, nz)] >= 0) continue;
      dist[m.idx(nx, nz)] = dist[cur] + 1;
      q.push_back(m.idx(nx, nz));
    }
  }
  int best = -1, bestI = m.idx(1, 1);
  for(int i = 0; i < m.W * m.H; i++) if(dist[i] > best){ best = dist[i]; bestI = i; }
  m.exitX = bestI % m.W; m.exitZ = bestI / m.W;
  // key cells: spread out on floor cells
  m.keyCells.clear();
  std::vector<int> floors;
  for(int i = 0; i < m.W * m.H; i++) if(m.grid[i] == 0 && dist[i] > 6) floors.push_back(i);
  for(int i = (int)floors.size() - 1; i > 0; i--) std::swap(floors[i], floors[rng.range(0, i)]);
  for(int i = 0; i < 24 && i < (int)floors.size(); i++) m.keyCells.push_back(floors[i]);
  // hunters: up to six start cells, on the player's side of the maze and spread out, so
  // three to five of them do not all sit in one corner of a 180 m map
  m.monsterCells.clear();
  for(int pass = 0; pass < 3 && (int)m.monsterCells.size() < 6; pass++){
    int lo = pass == 0 ? 6 : (pass == 1 ? 4 : 3), hi = pass == 0 ? 14 : (pass == 1 ? 20 : 30);
    int apartMin = pass == 0 ? 9 : (pass == 1 ? 7 : 5);
    for(int i = 0; i < (int)floors.size() && (int)m.monsterCells.size() < 6; i++){
      int c = floors[floors.size() - 1 - i];
      if(dist[c] < lo || dist[c] > hi) continue;
      bool apart = true;
      int cx2 = c % m.W, cz2 = c / m.W;
      for(int other : m.monsterCells){
        int ox = other % m.W, oz = other / m.W;
        if(std::abs(ox - cx2) + std::abs(oz - cz2) < apartMin){ apart = false; break; }
      }
      if(apart) m.monsterCells.push_back(c);
    }
  }
}

// ---------------------------------------------------------------- textures
static GLuint texFromPixels(int w, int h, const unsigned char* px);
static std::string g_assetRoot = "";
// Breadcrumb hook: on Android it lands in the log file, everywhere else it does nothing.
#ifdef ANDROID
extern "C" void mazeAndroidLog(const char* msg);
static void crumb(const char* m){ mazeAndroidLog(m); }
#else
static void crumb(const char*) {}
#endif
static float devAnimHold = -1.0f;
static int atRoomShot = -1;         // capture hook: stand in the middle of room N
static int atItemShot = -1;         // capture hook: stand in front of room item N and look at it
static int atItemKind = -1;         // capture hook: force that piece to hold this item kind
static int g_itemCard = -1;         // capture only: draw item N alone in front of the lens, no HUD
static int verifyPick = 0;          // verifier: pick a room item up through the real path and report
static int giveItem = -1;           // capture hook: put item kind N in slot 1 for a HUD shot
static float zoomHold = -1.0f;      // capture hook: hold the zoom at a fixed point  // capture hook: hold the device slide at a fixed point
static bool g_calmShot = false;   // screenshot only: holds the hunters in their patrol state
static GLuint texFromFile(const char* rel, GLuint fallback){
  if(g_assetRoot.empty() && rel == nullptr) return fallback;
  std::string path = g_assetRoot + rel;
  int w = 0, h = 0, n = 0;
  unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
  if(!px) return fallback;
  GLuint t = texFromPixels(w, h, px);
  stbi_image_free(px);
  return t;
}
static GLuint texFromPixels(int w, int h, const unsigned char* px){
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  return t;
}

// generated in code, no external files
static GLuint makeFloorTexture(){
  const int S = 256;
  std::vector<unsigned char> px(S * S * 4);
  Rng r(7);
  for(int y = 0; y < S; y++)
    for(int x = 0; x < S; x++){
      int tile = 32;
      bool grout = (x % tile < 3) || (y % tile < 3);
      float n = r.next() * 0.12f;
      float v = grout ? 0.28f : 0.62f + n;
      // grime streaks
      if(!grout && ((x * 7 + y * 3) % 97) < 5) v *= 0.86f;
      unsigned char c = (unsigned char)clampf(v * 255.0f, 0, 255);
      size_t i = ((size_t)y * S + x) * 4;
      px[i + 0] = c; px[i + 1] = (unsigned char)(c * 0.97f); px[i + 2] = (unsigned char)(c * 0.92f); px[i + 3] = 255;
    }
  return texFromPixels(S, S, px.data());
}
static GLuint makeWallTexture(){
  const int S = 256;
  std::vector<unsigned char> px(S * S * 4);
  Rng r(11);
  for(int y = 0; y < S; y++)
    for(int x = 0; x < S; x++){
      float base = 0.46f + r.next() * 0.10f;
      if((y % 64) < 2) base *= 0.72f;             // form-work seams
      if(((x + y / 2) % 128) < 2) base *= 0.86f;
      float streak = std::sin((x * 0.09f) + std::sin(y * 0.02f) * 3.0f) * 0.04f;
      float v = clampf(base + streak, 0.0f, 1.0f);
      size_t i = ((size_t)y * S + x) * 4;
      unsigned char c = (unsigned char)(v * 255.0f);
      px[i + 0] = (unsigned char)(c * 0.98f); px[i + 1] = (unsigned char)(c * 0.99f); px[i + 2] = c; px[i + 3] = 255;
    }
  return texFromPixels(S, S, px.data());
}

static bool bfsPath(const Maze& m, int sx, int sz, int tx, int tz, std::vector<int>& out){
  out.clear();
  if(m.isWall(sx, sz) || m.isWall(tx, tz)) return false;
  std::vector<int> prev((size_t)m.W * m.H, -2);
  std::vector<int> q; q.push_back(m.idx(sx, sz)); prev[m.idx(sx, sz)] = -1;
  const int ox[4] = { 1, -1, 0, 0 }, oz[4] = { 0, 0, 1, -1 };
  for(size_t i = 0; i < q.size(); i++){
    int cur = q[i];
    if(cur == m.idx(tx, tz)) break;
    int cx = cur % m.W, cz = cur / m.W;
    for(int d = 0; d < 4; d++){
      int nx = cx + ox[d], nz = cz + oz[d];
      if(m.isWall(nx, nz)) continue;
      int ni = m.idx(nx, nz);
      if(prev[ni] != -2) continue;
      prev[ni] = cur; q.push_back(ni);
    }
  }
  if(prev[m.idx(tx, tz)] == -2) return false;
  for(int cur = m.idx(tx, tz); cur != -1; cur = prev[cur]) out.push_back(cur);
  std::reverse(out.begin(), out.end());
  return true;
}

#ifdef MAZE_GLES2
// ES 2.0 has no glBlitFramebuffer. The present step draws the finished frame into the target as one
// textured triangle instead of blitting it. Same picture; only the phone build takes this path.
static void presentToTarget(Platform* pf, GLuint prog, GLuint vao, GLuint srcTex){
  glBindFramebuffer(GL_FRAMEBUFFER, pf->targetFbo());
  glViewport(0, 0, pf->width, pf->height);
  glDisable(GL_DEPTH_TEST);
  glUseProgram(prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, srcTex);
  glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glEnable(GL_DEPTH_TEST);
}
#endif

// ---------------------------------------------------------------- shaders
static const char* WORLD_VS =
  "#version 330 core\n"
  "layout(location=0) in vec3 aPos;\nlayout(location=1) in vec3 aNrm;\nlayout(location=2) in vec2 aUV;\n"
  "uniform mat4 uVP;\n"
  "out vec3 vWorld; out vec3 vNrm; out vec2 vUV; out vec3 vCol;\n"
  "void main(){ vWorld=aPos; vNrm=aNrm; vUV=aUV; vCol=vec3(1.0); gl_Position=uVP*vec4(aPos,1.0); }\n";
static const char* WORLD_FS =
  "#version 330 core\n"
  "in vec3 vWorld; in vec3 vNrm; in vec2 vUV; in vec3 vCol;\n"
  "uniform sampler2D uTex;\n"
  "uniform vec3 uCam, uTorchPos, uTorchDir, uMoonDir, uFogColor;\n"
  "uniform float uTorchOn, uTorchRange, uFogNear, uFogFar, uAmbient, uTint, uFlashAmt;\n"
  "uniform vec3 uTintCol;\n"
  "uniform float uBright;\n"
  // a small fill that follows the other player: one character, so the cost is one distance test.
  // Zero gain everywhere else, so nothing else in the world changes.
  "uniform vec3 uFillPos; uniform float uFillGain, uFillRadius, uCap;\n"
  "out vec4 FragColor;\n"
  "void main(){\n"
  "  vec3 N=normalize(vNrm);\n"
  "  vec3 base=texture(uTex,vUV).rgb*uTint*uTintCol*vCol;\n"
  "  float moon=max(dot(N,uMoonDir),0.0)*0.42;\n"
  "  vec3 L=uTorchPos-vWorld; float d=length(L); L/=max(d,0.001);\n"
  "  float cone=smoothstep(0.72,0.985,dot(-L,uTorchDir));\n"
  "  float atten=1.0/(1.0+0.07*d*d);\n"
  "  float spot=max(dot(N,L),0.0)*cone*atten*uTorchOn*4.4;\n"
  "  spot=spot/(1.0+spot*0.45);\n"
  "  float dc=length(vWorld-uCam);\n"
  // the beam is the light. What is left is a tight pool at the feet and nothing else: no ambient
  // fill worth the name, no moon wash, no haze to see shapes by.
  "  float pool=1.0/(1.0+2.30*dc*dc);\n"
  // the ultra flash is a light at the camera: it throws the room up, then falls off with distance
  "  float fl=uFlashAmt*(1.0/(1.0+0.09*dc*dc))*max(dot(N,normalize(uCam-vWorld)),0.15);\n"
  // the other player is the one thing the eye must find at any range the maze allows: a body-sized
  // halo around him, fading with the camera's distance instead of cutting off at a fixed radius
  "  float fd=length(vWorld-uFillPos); float fa=1.0-smoothstep(1.15,1.75,fd);   // the whole body, head to boots\n"
  "  float fdist=length(uFillPos-uCam);\n"
  "  float fcam=1.0-smoothstep(13.0,17.5,fdist);\n"
  "  float fboost=1.0+1.1*smoothstep(3.0,12.0,fdist);   // hold his brightness as he gets further away\n"
  "  float fdim=1.0/(1.0+spot*0.7);   // the torch still wins where it lands, without erasing him\n"
  "  vec3 fillv=(base*0.70+vec3(0.46,0.47,0.50))*uFillGain*fa*fcam*fboost*fdim*(0.62+0.38*max(dot(N,vec3(0.0,1.0,0.0)),0.0));\n"
  "  vec3 col=base*(vec3(uAmbient*0.035)+vec3(0.55,0.66,0.85)*moon*0.05+vec3(1.0,0.93,0.80)*spot+vec3(0.62,0.66,0.80)*pool*0.34+vec3(1.00,0.97,0.93)*fl*3.0)+fillv;\n"
  "  float f=clamp((dc-uFogNear)/(uFogFar-uFogNear),0.0,1.0);\n"
  "  col=col*1.18*uBright; col=col/(col+0.62);\n"
  "  col=mix(col,min(col,vec3(0.55)),uCap);   // nothing on the other player clips to white\n"
  "  FragColor=vec4(mix(col,uFogColor,f),1.0);\n"
  "}\n";
static const char* PROP_VS =
  "#version 330 core\n"
  "layout(location=0) in vec3 aPos;\nlayout(location=1) in vec3 aNrm;\nlayout(location=2) in vec2 aUV;\n"
  "layout(location=3) in vec3 aCol;\n"
  "uniform mat4 uVP; uniform mat4 uModel; uniform float uVC;\n"
  "out vec3 vWorld; out vec3 vNrm; out vec2 vUV; out vec3 vCol;\n"
  "void main(){ vec4 w=uModel*vec4(aPos,1.0); vWorld=w.xyz; vNrm=mat3(uModel)*aNrm; vUV=aUV; vCol=mix(vec3(1.0),aCol,uVC); gl_Position=uVP*w; }\n";
// the sky triangle carries its own corners as an attribute: gl_VertexID and bit shifts do not exist
// in GLSL ES 1.00, and the phone build has to compile this same shader.
static const char* SKY_VS =
  "#version 330 core\n"
  "layout(location=0) in vec2 aCorner;\n"
  "out vec2 vUV;\n"
  "void main(){ vUV=aCorner; gl_Position=vec4(aCorner*2.0-1.0,0.999,1.0); }\n";
static const char* SKY_FS =
  "#version 330 core\n"
  "in vec2 vUV; out vec4 FragColor;\n"
  "uniform vec3 uFwd,uRight,uUp,uMoonDir;\n"
  "uniform float uTanHalf,uAspect;\n"
  "float hash(vec2 p){ return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453); }\n"
  "void main(){\n"
  "  vec2 ndc=vUV*2.0-1.0;\n"
  "  vec3 dir=normalize(uFwd+uRight*(ndc.x*uTanHalf*uAspect)+uUp*(ndc.y*uTanHalf));\n"
  "  float h=clamp(dir.y*0.5+0.5,0.0,1.0);\n"
  "  vec3 col=mix(vec3(0.035,0.075,0.115),vec3(0.005,0.012,0.03),pow(h,0.65));\n"
  "  // stars: hash on a spherical grid\n"
  "  vec2 sc=vec2(atan(dir.z,dir.x)*6.5, dir.y*11.0);\n"
  "  vec2 cell=floor(sc*14.0);\n"
  "  float rnd=hash(cell);\n"
  "  vec2 f=fract(sc*14.0)-0.5;\n"
  "  float star=step(0.985,rnd)*smoothstep(0.42,0.0,length(f))*(0.55+0.45*sin(rnd*60.0));\n"
  "  col+=vec3(0.85,0.9,1.0)*star*clamp(dir.y*1.6,0.0,1.0);\n"
  "  // moon disc plus halo\n"
  "  float md=dot(dir,normalize(uMoonDir));\n"
  "  col+=vec3(0.55,0.62,0.75)*smoothstep(0.9955,0.9990,md)*0.35;\n"
  "  col+=vec3(0.95,0.96,0.90)*smoothstep(0.9993,0.9997,md);\n"
  "  FragColor=vec4(col,1.0);\n"
  "}\n";

// ---- the handheld: the panel is drawn into its own texture, then hung in front of the
// camera as a real quad, so it tilts and moves with the head bob instead of sitting flat on the glass
static const char* DEV_VS =
  "#version 330 core\n"
  "layout(location=0) in vec3 aPos;\nlayout(location=1) in vec2 aUV;\n"
  "uniform mat4 uVP; out vec2 vUV;\n"
  "void main(){ vUV=aUV; gl_Position=uVP*vec4(aPos,1.0); }\n";
static const char* DEV_FS =
  "#version 330 core\n"
  "in vec2 vUV; out vec4 FragColor; uniform sampler2D uTex;\n"
  "void main(){ FragColor=texture(uTex,vUV); }\n";

// ---- screen effects: one fullscreen pass between the 3D render and the HUD.
// Every effect is a uniform, so switching one off costs nothing but the instruction.
static const char* FX_FS =
  "#version 330 core\n"
  "in vec2 vUV; out vec4 FragColor;\n"
  "uniform sampler2D uScene;\n"
  "uniform float uTime, uAspect, uCurve, uVig, uChroma, uGrain, uFog, uGrade, uVhs, uBloom;\n"
  "uniform float uFlash; uniform vec2 uFlashPos;\n"
  "float hash(vec2 p){ return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453); }\n"
  "void main(){\n"
  "  vec2 uv=vUV;\n"
  "  if(uCurve>0.001){ vec2 c=uv*2.0-1.0; c*=1.0+uCurve*0.20*dot(c,c); uv=c*0.5+0.5; }\n"
  "  if(uVhs>0.001){\n"
  "    // one soft tracking band that fades in and out in y, plus a slow wobble. It used to switch\n"
  "    // on per row band with step(), which tore the frame in two straight across: on the handheld\n"
  "    // that read as the panel being cut in half. A continuous envelope cannot tear anything.\n"
  "    float ph=fract(hash(vec2(floor(uTime*3.0),17.0)));\n"
  "    float by=0.10+0.80*ph;\n"
  "    float bw=0.05+0.05*fract(ph*13.7);\n"
  "    float tb=clamp(1.0-abs(uv.y-by)/bw,0.0,1.0); tb*=tb;\n"
  "    uv.x+=uVhs*(tb*0.018*sin(uv.y*70.0+uTime*11.0)+0.0012*sin(uv.y*26.0+uTime*2.3));\n"
  "  }\n"
  "  bool inside = uv.x>0.0 && uv.x<1.0 && uv.y>0.0 && uv.y<1.0;\n"
  "  vec2 d=uv-0.5;\n"
  "  vec3 col;\n"
  "  if(uChroma>0.001){\n"
  "    float ca=uChroma*0.006;\n"
  "    col=vec3(texture(uScene,uv+d*ca).r, texture(uScene,uv).g, texture(uScene,uv-d*ca).b);\n"
  "  } else col=texture(uScene,uv).rgb;\n"
  "  if(!inside) col=vec3(0.0);\n"
  "  if(uBloom>0.001){\n"
  "    vec3 bl=vec3(0.0);\n"
  "    for(int i=0;i<8;i++){\n"
  "      float a=float(i)*0.7853982;\n"
  "      bl+=texture(uScene, uv+vec2(cos(a),sin(a))*0.0075*vec2(1.0,1.0)).rgb;\n"
  "    }\n"
  "    bl*=0.125;\n"
  "    bl=max(bl-vec3(0.42), vec3(0.0));\n"
  "    col+=bl*uBloom*1.6;\n"
  "  }\n"
  "  if(uGrade>0.001){\n"
  "    float l=dot(col, vec3(0.299,0.587,0.114));\n"
  "    col=mix(col, vec3(l*0.84, l*1.03, l*0.99), uGrade*0.75);\n"
  "  }\n"
  "  if(uFog>0.001){\n"
  "    float low=smoothstep(0.42, 0.0, uv.y);\n"
  "    col=mix(col, vec3(0.055,0.065,0.075), uFog*low*0.70);\n"
  "  }\n"
  "  if(uVig>0.001){\n"
  "    float vg=smoothstep(1.05, 0.28, length((uv-0.5)*vec2(uAspect,1.0)));\n"
  "    col*=mix(1.0, vg, uVig);\n"
  "  }\n"
  "  if(uFlash>0.001){\n"
  "    vec2 fp=(uv-uFlashPos)*vec2(uAspect,1.0);\n"
  "    float fr=length(fp);\n"
  "    float fa=atan(fp.y,fp.x);\n"
  "    float core=exp(-fr*fr*7.0);\n"
  "    float halo=exp(-fr*2.6);\n"
  "    float rays=pow(abs(cos(fa*7.0+0.4)),36.0)*exp(-fr*2.4);\n"
  "    float rays2=pow(abs(cos(fa*11.0)),60.0)*exp(-fr*3.6);\n"
  "    vec3 hot=vec3(1.0,0.985,0.96);\n"
  // the room is lit by the burst, so the frame lifts before anything is added on top of it
  "    col*= (1.0 + uFlash*1.15);\n"
  "    col+= hot*(core*uFlash*1.55 + halo*uFlash*0.40 + (rays+rays2)*uFlash*0.95);\n"
  // a shoulder, so highlights roll off to white instead of clipping to flat squares
  "    col=col/(col+vec3(0.85))*1.85;\n"
  "    col=mix(col, hot, clamp(core*uFlash*0.70,0.0,1.0));\n"
  "  }\n"
  "  if(uGrain>0.001){\n"
  "    float g=hash(uv*vec2(1280.0,720.0)+fract(uTime)*97.0)-0.5;\n"
  "    col+=g*uGrain*0.11;\n"
  "  }\n"
  "  FragColor=vec4(col,1.0);\n"
  "}\n";

struct Vertex { float px, py, pz, nx, ny, nz, u, v; };

struct Chunk {
  GLuint vao = 0, vbo = 0;
  int count = 0;
  Vec3 center;
  float half;
  std::vector<int> cells;
};

struct Diff {
  const char* label; int keys; int monsters;
  float patrol, chase, vision, hear;
  float loseSight, searchTime, pauseMin, pauseMax;
  int vents, batteries; float breathTime;
  const char* roster;      // who hunts you, in order: S slime, K skeleton, B bat
};
// speeds, sight, hearing and hunter patience match the web build's DIFF table
static const Diff DIFFS[6] = {
  { "PRACTICE",  8, 0, 1.7f, 2.9f,  0.0f, 0.55f, 2.5f,  8.0f, 2.0f, 5.0f, 14, 22, 18.0f, "" },
  { "EASY",      8, 3, 1.7f, 2.9f,  9.0f, 0.70f, 2.5f,  9.0f, 2.0f, 5.0f, 14, 18, 18.0f, "SKB" },
  { "NORMAL",   12, 3, 2.1f, 3.7f, 12.0f, 1.00f, 3.5f, 14.0f, 3.0f, 6.0f, 12, 16, 26.0f, "SKB" },
  { "HARD",     18, 3, 2.5f, 4.6f, 15.0f, 1.45f, 5.0f, 22.0f, 3.0f, 7.0f, 10, 14, 34.0f, "SKB" },
  { "NIGHTMARE",18, 4, 2.5f, 4.6f, 15.0f, 1.45f, 5.0f, 22.0f, 3.0f, 7.0f,  9, 12, 34.0f, "SKBB" },
  { "HELL",     24, 5, 3.0f, 6.4f, 18.0f, 1.75f, 7.0f, 30.0f, 4.0f, 8.0f,  8, 10, 44.0f, "SKKBB" },
};

// noise radii, straight from the web build's NOISE table
static float g_shotNoise = -1.0f;        // capture hook: hold the noise meter at a level
static bool g_hudOff = false;   // --hud-off photo hook: skip the HUD pass
static bool g_forceMap = false; // --map photo hook: keep the handheld raised in a session
static bool g_darkShot = false; // --net-dark photo hook: keep the torch out for a whole session
static const char* g_onlineScreen = nullptr;  // --online-screen menu|host|join: photo hook
static const char* g_typeText = nullptr;      // --type-text STR: type into the join field
static const char* g_tunnelTest = nullptr;   // --tunnel-test CMD: prove the child-process pipe
static bool g_onlineAuto = false;   // --online-auto: press the button the player would press
static bool g_tunnelWait = false;   // --tunnel-wait: hold the host screen until the address is up
static bool g_joinWait = false;     // --join-wait: hold the join screen until it says why it failed
static float g_autoDelay = 1.0f;    // --auto-delay SECS: how long the photo harness stands on the host screen
static bool g_serveNow = false;     // --serve-now: open the port without a tunnel (local capture)
static float g_friendDist = 0.0f;   // --friend-dist N: photo hook, stand the friend N metres off down a corridor
static float g_walkSecs = 0.0f;     // --walk-secs N: hold forward for N seconds after a join
static bool g_hunterShot = false;   // --hunter-shot photo hook: hold hunter 0 four metres ahead
static float g_photoYaw = 0.0f;  // --yaw-deg photo hook: turn the camera for a comparison shot
static std::string g_nameOverride;   // --my-name: photo hook, set the name without typing it
static bool g_remoteAway = false;     // --remote-away photo hook: he walks away from the camera, so the facing shows
static bool g_remoteYawLegacy = getenv("MAZE_REMOTE_YAW_LEGACY") != nullptr;   // photo hook: the old facing, for a before shot
static float g_walkPhase = -1.0f; // --net-walk-phase photo hook: hold the friend mid-stride for a still
static float g_flashHold = -1.0f;        // capture hook: hold the ultra flash at this age in seconds
static bool g_aimAtMonster = false;      // capture hook: keep the camera on the nearest hunter
static float g_shotBattery = -1.0f;      // capture hook: hold the torch charge at a level
// the five things you can carry: one per slot, four slots
enum { IT_BATTERY = 0, IT_BOTTLE, IT_FLASH, IT_TIMER, IT_ENERGY, IT_COUNT };
static const char* ITEM_NAME[IT_COUNT] = { "BATTERY", "BOTTLE", "ULTRAFLASH", "EGG TIMER", "ENERGY CAN" };
// the same five, short enough to sit inside a 58 px slot at a size you can still read
static const char* ITEM_SHORT[IT_COUNT] = { "BATTERY", "BOTTLE", "FLASH", "TIMER", "ENERGY" };

static const float NOISE_WALK = 4.5f, NOISE_RUN = 10.0f, NOISE_CROUCH = 1.6f,
                   NOISE_JUMP = 6.0f, NOISE_LAND = 7.5f, NOISE_DROP = 9.0f;

struct Key { float x, z; bool taken = false; };
struct Vent { float x, z; };
// who a hunter is: the model, the tint and the senses all follow from this
enum { KIND_SKEL = 0, KIND_BAT = 1, KIND_SLIME = 2 };
static const char* KIND_NAME[3] = { "skeleton", "bat", "slime" };
struct Monster {
  float x = 0, z = 0;
  int kind = KIND_SKEL;    // KIND_SKEL / KIND_BAT / KIND_SLIME
  float speedMul = 1.0f;   // its own share of the difficulty's patrol and chase speed
  float visionMul = 1.0f;  // its own share of the difficulty's sight range
  float loseMul = 1.0f;    // how long it keeps chasing after it loses sight, as a share
  float speed = 2.0f;
  int state = 0;           // 0 patrol, 1 chase, 2 search
  std::vector<int> path;
  int pathI = 0;
  float repathT = 0, searchT = 0;
  float lastSeenX = 0, lastSeenZ = 0;
  float yaw = 0, animT = 0;
  float pauseT = 0, unseenT = 0;
  float blindT = 0.0f;     // >0: blinded by the ultra flash, standing still, cannot see or catch
  int goalX = -1, goalZ = -1;   // the cell the current path leads to
  // searching: it stops where it lost you, listens, then works round the flanks
  float listenT = 0, searchAng = 0;
  int searchPts = 0;
  // its own sound, so you hear it before you see it
  float stepT = 0, breathT = 0;
};

struct Can { float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, spin = 0; bool landed = false; float t = 0; int kind = 0; float fuse = 0; };   // kind 1 bottle, 2 egg timer
struct Battery { float x = 0, z = 0; bool taken = false; };
struct Note { float x = 0, z = 0; std::string text; bool code = false; };
struct Encounter {
  bool active = false, done = false, listening = false, holding = false;
  float t = 0, total = 0, breath = 100, susp = 0, phaseT = 2.0f;
  float closetX = 0, closetZ = 0;
};

// CSS pixels to the ui text scale (the immediate-mode layer works in 11.5 px steps)
static inline float PXS(float px){ return px / 11.5f; }
// the browser build's v3 palette: cold concrete, amber torch
static const float AMB_R = 0.941f, AMB_G = 0.647f, AMB_B = 0.235f;   // #f0a53c
static const float INK_R = 0.776f, INK_G = 0.820f, INK_B = 0.855f;   // #c6d1da
static const float DIM_R = 0.545f, DIM_G = 0.604f, DIM_B = 0.659f;   // muted text
static const float BOR_R = 0.122f, BOR_G = 0.173f, BOR_B = 0.212f;   // #1f2c36

struct Game {
  Platform* p = nullptr;
  UiBatch ui;
  GLuint worldProg = 0, skyProg = 0, skyVao = 0, propProg = 0, cubeVao = 0, fxProg = 0, blitProg = 0, blitVao = 0, blitVbo = 0;
  GLuint devProg = 0, devFbo = 0, devCol = 0, devVao = 0, devVbo = 0;
  int devW = 0, devH = 0;
  Mat4 lastVP; Vec3 lastEye, lastRight, lastUp, lastFwd;
  void ensureDevTarget(int w, int h);
  bool setupMode = false; int setupStep = 0;
  void setupNext();
  void setupFinish(bool commit);
  void drawDevice3D();
  float uiScaleNow(){
    if(!st.uiAuto) return st.uiScale;
    // the GUI scale is tied to the resolution: 2K and 1080p 150%, 720p 100%, 480p 90%,
    // 360p 85%, 240p 75%. Read off the window height, so a resize or a mode change follows.
    int h = p->height;
    float s = 1.00f;
    if(h >= 1080) s = 1.50f;
    else if(h >= 720) s = 1.00f;
    else if(h >= 480) s = 0.90f;
    else if(h >= 360) s = 0.85f;
    else s = 0.75f;
    // The menus are laid out for about 1000 px of UI space across. A phone held upright hands us a
    // tall narrow window, and scaling on height alone gave a 480 px wide UI space, which clipped
    // every menu off both edges. Cap the scale so the width always fits, whatever the height is.
    float byWidth = (float)p->width / 1000.0f;
    if(s > byWidth) s = byWidth;
    if(s < 0.35f) s = 0.35f;
    return s;
  }
  GLuint floorTex = 0, wallTex = 0, metalTex = 0;
  GLuint floorVao = 0, floorVbo = 0;
  GLuint msFbo = 0, msCol = 0, msDepth = 0;
  int msW = 0, msH = 0;
  std::vector<Chunk> chunks;
  Maze maze;
  Frustum frustum;

  Vec3 pos{0, 1.62f, 0};
  float yaw = 0, pitch = 0;
  float stamina = 1.0f, battery = 1.0f;
  float vy = 0.0f, eyeY = 1.62f, canCooldown = 0.0f;
  bool grounded = true, crouching = false;
  float prevPX = 0.0f, prevPZ = 0.0f, playerSpd = 0.0f;   // measured player speed, for the bat's crouch rule
  std::vector<Can> cans;
  std::vector<Battery> batteries;
  std::vector<Note> notes;
  bool noteOpen = false, mapOpen = false;
  bool showPack = true;   // mobile: the pack bar is on screen unless INV hides it
  // four slot pack, one item per slot
  int inv[4] = { -1, -1, -1, -1 };
  int invSel = 0;
  struct RoomItem { float x, z, fx, fz; int kind; int type; bool taken; bool open; float openT; };
  // ---- step 3: host-authoritative replication, two players
  struct RemotePlayer { int id = 0; float x = 0, z = 0, yaw = 0; unsigned char flags = 0; int invKeys = 0; bool caught = false; std::string name; };
  // what the other player's model needs and the wire does not carry: how long it has been animating
  // and whether it moved since the last snapshot. Position and facing come from the host.
  struct RemoteView { int id = 0; float x = 0, z = 0, yaw = 0, animT = 0.0f, speed = 0.0f; bool moving = false; };
  std::vector<RemoteView> remoteViews;
  void netSyncRemoteViews(float dt);
  bool netIsHost = false, netIsClient = false, netHelloSent = false;
  int netMyId = 0;
  unsigned int netWorldSeed = 0;
  int netWorldDiff = 2;
  std::string netRoom;
  std::string netPlayerName, netPeerName, netHostName;   // who I am, who joined me, who I joined
  std::vector<RemotePlayer> remotes;
  double netSnapT = 0.0, netInputT = 0.0, netClock = 0.0;
  unsigned int netTick = 0;
  int netSnapsSent = 0, netSnapsRecv = 0, netWelcomed = 0;
  unsigned long long netLastHash = 0;
  float netRemoteTravelled = 0.0f;
  unsigned long long netBuildHash = 0;
  float netSeenRemoteTravelled = 0.0f;
  float netLastSeenX = -1e9f, netLastSeenZ = -1e9f, netMyTravelled = 0.0f;
  int netUsesSent = 0, netUsesOk = 0, netUsesRefused = 0, netGrants = 0, netCaught = 0, netBlinded = 0, netCans = 0, netWins = 0;
  bool netCaughtFlag = false;
  unsigned long long netWorldHash();
  unsigned long long netItemHash();
  unsigned long long netMonsterHash();
  void netMoveRemote(RemotePlayer& rp, float dt);
  void netStep(float dt);
  void netBuildFromHost(unsigned int seed, int diff);
  std::vector<RoomItem> roomItems;
  float roomRegenT[64] = {0};
  int roomLeft[64] = {0};
  unsigned irng = 987654321u;      // seeded from runSeed in buildWorld: the world's only generator
  float zoomT = 0.0f, boostT = 0.0f, flashT = 0.0f;
  float flashDur = 1.70f;          // how long the ultra flash burns for, in seconds
  float effFov = 70.0f;
  float devAnim = 0.0f;            // 0 parked under the bottom edge, 1 up in his hand
  int noteIdx = -1;
  float nearNoteD = 1e9f; int nearNote = -1; bool nearDoor = false;
  int lookItem = -1;
  int lookBed = -1;                       // the bed the crosshair is on, for getting under it
  int searchIdx = -1; float searchT = 0.0f, searchX = 0.0f, searchZ = 0.0f;
  struct Toast { std::string text; float t = 0.0f; int count = 1; };
  std::vector<Toast> toasts;
  struct Mote { float x = 0, y = 0, z = 0, vy = 0, ph = 0; };
  std::vector<Mote> motes;
  float noiseLevel = 0.0f, danger = 0.0f;
  float ambT = 7.0f, breathT = 0.0f, monBreathT = 0.0f;
  Encounter enc;
  float hideX = 0, hideZ = 0;
  bool torchOn = true;
  float timeSec = 0;
  int state = 0;              // 0 menu, 1 playing, 2 paused
  std::vector<uint8_t> visible;   // per-cell visibility from the camera cell
  int visCellX = -1, visCellZ = -1, visEyeX = -1, visEyeZ = -1;
  float aimYaw = 0.0f, aimPitch = 0.0f;   // where the camera is easing to
  bool msOk = true;                 // false once the driver refuses a 4x multisample target
  int peekForce = 0; float peekLeanForce = 0.0f;
  bool standPinned = false; float standX = 0, standZ = 0, standYaw = 0;
  float peekRoom();
  float wallGap(float x, float z);
  int drawnChunks = 0, totalChunks = 0;

  // gameplay
  int diffIdx = 2;                 // NORMAL
  int keysNeeded = 12, keysTaken = 0;
  std::vector<Key> keys;
  std::vector<Monster> monsters;
  float doorX = 0, doorZ = 0;
  bool doorOpen = false;
  int menuSel = 0;                 // 0 PLAY, 1 ONLINE, 2 SETTINGS, 3 QUIT
  // ---- online menu: host starts its own tunnel, join takes an address, both stay inside the game
  int onlineSel = 0;               // 0 HOST, 1 JOIN, 2 BACK
  bool nameFocus = false;          // the ONLINE screen's name box has the typing
  int tunnelState = 0;             // 0 idle, 1 starting, 2 up, 3 failed
  int netPort = 47101;
  std::string hostAddr, joinAddr, onlineMsg, tunnelTail;
  bool hostReady = false;          // the host's port is open and the run is live, screen or no screen
  int tunnelBytes = 0;             // everything cloudflared has said, so a full pipe shows up as a stalled count
  bool joining = false;            // the join screen is waiting for the other side to answer
  double joinT0 = 0;
  int tunnelTries = 0;             // quick tunnels are rate limited, so a failure retries itself
  double tunnelRetryAt = 0;
  ChildProc* tunnel = nullptr;
  int modeSel = 0, pauseSel = 0, endSel = 0;
  bool newBest = false;
  uint32_t runSeed = 0;
  int diffSel = 2;
  float lean = 0;                  // -1 left, +1 right
  bool hidden = false;
  std::vector<Vent> vents;
  bool nearVent = false;
  float winT = 0;
  Audio audio;
  CutscenePlayer intro;          // the intro cutscene: streamed frames plus its own audio clock
  ObjMesh monMesh[3];
  SkelModel skelHunter, skelBat, skelSlime;   // CC0 rigged monsters, skinned on the CPU
  SkelModel skelFriend;                       // the other player: built in code, not shipped as an asset
  GLuint hunterTex = 0, whiteTex = 0, shadowTex = 0;
  ObjMesh mKey, mDoor, mBattery, mCan, mGrate, mKeypad, mNote;   // CC0 prop models
  // the item models built here, as lists of parts: every item is one object made of a few
  // surfaces of revolution, each part with its own shade so it reads at a glance
  ObjMesh mBottle;   // the bottle stays a single lathe mesh: it already reads correctly
  struct ItemPart { ObjMesh m; float shade; };
  std::vector<ItemPart> mBatteryP, mFlashP, mTimerP;
  void drawItemParts(const std::vector<ItemPart>& parts, const Mat4& base, float scale, const float col[3], float bright = 1.35f);
  float propT = 0.0f;      // clock for the prop animation
  float doorAnim = 0.0f;   // 0 shut, 1 fully swung open
  float doorSide = 0.0f;   // which side of the gate plane you were last on, so it cannot swallow you
  // item 9: keys go in one at a time, each one flown from the hand into the lock plate
  bool inserting = false, insFreeze = false;
  float insT = 0.0f, insDur = 0.62f, plateFlash = 0.0f;
  int dbgKeyDrawn = 0, dbgKeyCulled = 0;   // key markers drawn / hidden by a wall, per frame
  unsigned dbgKeyMask = 0, dbgKeyCullMask = 0;   // which key indices those were
  float doorYaw = 0.0f;    // turns the whole door assembly to face the corridor
  float grateAnim = 0.0f;  // the vent grille over the player's head, 0 shut 1 lifted
  Settings st;
  std::string cfgPath;
  float fps = 0.0f, bobT = 0.0f, bobOff = 0.0f;
  // head bob, one curve per movement state
  float bobPhase = 0.0f, bobY = 0.0f, bobX = 0.0f, bobRoll = 0.0f, landDip = 0.0f, landVel = 0.0f;
  float moveF = 0.0f, moveS = 0.0f;      // smoothed walk input, for a body that eases
  // carried items and the pickup under the crosshair
  int invKeys = 0, invBatteries = 0;
  int lookKey = -1, lookBatt = -1;
  void drawDevice(float W, float H);
  void drawOnline(float W, float H);
  void onlineInput();
  void tunnelStart(); void tunnelPoll(); void tunnelStop();
  void startHostSession(); void startJoinSession(); void hostOpen();
  void drawInventory(float W, float H);
#ifdef MAZE_GLES2
  void drawTouchControls(float W, float H, float uis);
#endif
#ifndef MAZE_GLES2
  // in-game updates: the panel is drawn over the title menu, the work happens off the main thread
  bool updPanel = false;
  void drawUpdatePanel(float W, float H);
  bool updatePanelInput();
#endif
#ifdef MAZE_GLES2
  // the layout editor (state 23)
  int edSel = -1;
  bool edDown = false, edDrag = false;
  float edDX = 0.0f, edDY = 0.0f, edFlash = 0.0f;
  char edMsg[72] = {0};
  float edEntry[mobileui::slotCount * 3] = {0};
  void openLayoutEditor();
  void layoutEditorInput();
  void drawLayoutEditor();
  void fixPauseOverlap();
#endif
  int roomAt(float x, float z);
  void spawnRoomItems(bool all);
  void spawnOneRoom(int r);
  void updateRoomItems(float dt);
  float frand(){ irng = irng * 1664525u + 1013904223u; return (float)(irng >> 8) / 16777216.0f; }
  void seedRng(uint32_t s){ irng = s ? s * 2654435761u + 1u : 1u; }
  int randi(int n){ if(n <= 0) return 0; int v = (int)(frand() * (float)n); return v < 0 ? 0 : (v >= n ? n - 1 : v); }
  bool seesPoint(float x, float z, float maxDist);
  bool takeRoomItem(int idx);
  bool aimedAtNearestVent(){
    float bestD = 1e9f, bx = 0, bz = 0;
    for(auto& v : vents){
      float dx = v.x - pos.x, dz = v.z - pos.z;
      float dd = dx * dx + dz * dz;
      if(dd < bestD){ bestD = dd; bx = v.x; bz = v.z; }
    }
    if(bestD > 1.25f * 1.25f) return false;
    return aimedAt(bx, bz, 0.94f);
  }
  int setTab = 0, setRow = 0, rebindAction = -1, settingsReturn = 0;
  Settings pend;                  // settings edits land here until APPLY
  bool settingsInit = false; float applyFlash = 0.0f;
  void applySettings();
  float mouseX = 0, mouseY = 0;    // framebuffer pixels, for the mouse-driven menus
  float presetArrowC[4] = {-1,-1,-1,-1};   // the two preset arrows, centres, recorded as they are drawn
  bool clickNow = false;
  int uiClickRow = -1;             // a settings row the mouse clicked, consumed by settingsInput
  GLuint sceneFbo = 0, sceneCol = 0, sceneDepth = 0, postFbo = 0, postCol = 0;
  int postW = 0, postH = 0;
  void ensurePostTarget(int w, int h);
  int sceneW = 0, sceneH = 0;
  float stepT = 0.0f;
  bool usedAssets = false;
  float uiTime = 0.0f;        // clock for the css-style motion (shine sweep, blinking warning)
  // css animation state, one value per animated element
  std::vector<float> animV;
  float animStep(int id, bool target, float rate);
  int transFrom = -1, transTo = -1;      // screen slide: .slideOutUp / .slideInUp
  float transT = 0.0f, transDur = 0.9f;
  bool transUp = true;
  float tabAnimX = -1.0f, tabAnimW = 0.0f;   // .tab underline slide
  bool tabSlideHold = false;                 // freeze the underline mid-slide for a capture
  bool uiTimeFreeze = false;                 // hold the motion clock so a capture lands mid-animation
  bool transFreeze = false;                  // hold a screen slide mid-flight for a capture
  float shinePhaseOverride = -1.0f;          // freeze-frame of the .btn::before sweep for a capture
  float battShown = 1.0f;                    // #batteryBar width .2s / background .3s
  const char* shineId = nullptr;             // .btn::before one-shot sweep
  float shineStart = -9.0f;
  void goScreen(int to, bool up);
  void drawScreenState(float W, float H);
  void drawBootLayers(float W, float H);
  float loadT = 0.25f;        // boot splash, as #loadingScreen
  float fadeT = 1.1f;         // the black #fader fading out after boot

  void init(Platform* pl);
  void buildWorld(uint32_t seed);
  void rebuildChunks();
  void updateVisibility();
  void updatePlayer(float dt);
  void updateGame(float dt);
  void drawProps(const Mat4& vp, const Vec3& fwd);
  Mat4 modelFor(float x, float y, float z, float sx, float sy, float sz);
  void render();
  void drawHud();
  bool solidAt(float x, float z);
  void startRun(bool keepMaze = false);
  void useUltraFlash();          // the ultra flash: the burst, the light, and blinding the hunters
  float ultraFlashEnv() const;   // 0..1 envelope of the burst, used by the light and the FX pass
  void beginIntro();             // Keys mode -> Enter Maze: play the cutscene, then start the run
  void updateCutscene(float dt);
  void drawCutscene(float W, float H);
  void buildPreview();
  void emitNoise(float x, float z, float radius);
  void startEncounter();
  void toast(const char* text);
  void updateAtmosphere(float dt);
  void updateEncounter(float dt);
  void ensureSceneTarget(int w, int h);
  void ensureMsTarget(int w, int h);
  void settingsInput();
  void saveCfg();
  void drawSettings();
  // the browser build's chrome, rebuilt on the 2D layer
  bool hit(float x, float y, float w, float h) const { return mouseX >= x && mouseX <= x + w && mouseY >= y && mouseY <= y + h; }
  void screenBg(float W, float H, float dim);
  void glow(float cx, float cy, float rad, float r, float g, float b, float a);
  void titleBlock(float cx, float y, const char* title, const char* sub);
  bool menuButton(float cx, float cy, float w, float h, const char* label, const char* sub, int kind, bool forceHot = false);
  // v3 chrome widgets, one per element the browser build styles
  void cardBox(float x, float y, float w, float h, float a = 1.0f);
  void panelBox(float x, float y, float w, float h);
  void paperBox(float x, float y, float w, float h, float tilt = 0.0f);
  void statChip(float x, float y, float w, const char* val, const char* lab);
  bool btn3(float cx, float y, float w, const char* label, const char* sub, int kind, bool hot = false, float hOverride = 0.0f);
  // one way to ask "is this action down / was it pressed": on the phone only the on-screen control
  // raises it, on the desktop it is the key or mouse binding as always
  bool aDown(int a);
  bool aPressed(int a);
  void meterBar(float x, float y, float w, float h, float t, float r, float g, float b);
  void togglePill(float x, float y, bool on);
  void keyCell(float x, float y, float w, const char* txt, bool listening);
  void segBox(float x, float y, const char* a, const char* b, bool secondOn);
  void endTitle(float cx, float y, const char* txt, bool green);
  bool aimedAt(float x, float z, float maxCos);
  void applySlider(int tab, int row, float t);
};

static uint32_t gridHash(const Maze& m){
  uint32_t h = 2166136261u;
  for(size_t i = 0; i < m.grid.size(); i++){ h ^= (uint32_t)(unsigned char)m.grid[i]; h *= 16777619u; }
  h ^= (uint32_t)m.spawnX * 31u; h ^= (uint32_t)m.spawnZ * 131u;
  h ^= (uint32_t)m.exitX * 17u; h ^= (uint32_t)m.exitZ * 71u;
  for(size_t i = 0; i < m.keyCells.size(); i++){ h ^= (uint32_t)m.keyCells[i] + 0x9e3779b9u + (h << 6) + (h >> 2); }
  return h;
}

bool Game::solidAt(float x, float z){
  int cx = (int)std::floor(x / CELL), cz = (int)std::floor(z / CELL);
  return maze.isWall(cx, cz);
}

void Game::buildWorld(uint32_t seed){
  seedRng(seed);                     // the whole world comes off runSeed and nothing else
  generateMaze(maze, seed);
  pos = Vec3((maze.spawnX + 0.5f) * CELL, 1.62f, (maze.spawnZ + 0.5f) * CELL);
  yaw = 0; pitch = 0; timeSec = 0; stamina = 1; battery = 1; torchOn = true;
  rebuildChunks();
  updateVisibility();
}

void Game::rebuildChunks(){
  for(auto& c : chunks){ if(c.vao) glDeleteVertexArrays(1, &c.vao); if(c.vbo) glDeleteBuffers(1, &c.vbo); }
  chunks.clear();
  const int CH = 8;
  int ncx = (maze.W + CH - 1) / CH, ncz = (maze.H + CH - 1) / CH;
  std::vector<std::vector<Vertex>> verts((size_t)ncx * ncz);
  std::vector<std::vector<int>> cells((size_t)ncx * ncz);
  auto pushFace = [&](int ci, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Vec3& n, float uvScale){
    auto& out = verts[ci];
    Vertex va{ a.x,a.y,a.z, n.x,n.y,n.z, 0,0 }, vb{ b.x,b.y,b.z, n.x,n.y,n.z, uvScale,0 },
           vc{ c.x,c.y,c.z, n.x,n.y,n.z, uvScale,uvScale }, vd{ d.x,d.y,d.z, n.x,n.y,n.z, 0,uvScale };
    out.push_back(va); out.push_back(vb); out.push_back(vc);
    out.push_back(va); out.push_back(vc); out.push_back(vd);
  };
  for(int z = 0; z < maze.H; z++)
    for(int x = 0; x < maze.W; x++){
      if(maze.grid[maze.idx(x, z)] != 1) continue;
      bool adj = !maze.isWall(x + 1, z) || !maze.isWall(x - 1, z) || !maze.isWall(x, z + 1) || !maze.isWall(x, z - 1);
      if(!adj) continue;
      int ci = (z / CH) * ncx + (x / CH);
      cells[ci].push_back(maze.idx(x, z));
      float x0 = x * CELL, x1 = x0 + CELL, z0 = z * CELL, z1 = z0 + CELL, y0 = 0, y1 = WALL_H;
      if(!maze.isWall(x + 1, z)) pushFace(ci, Vec3(x1,y0,z1), Vec3(x1,y0,z0), Vec3(x1,y1,z0), Vec3(x1,y1,z1), Vec3(1,0,0), 1.0f);
      if(!maze.isWall(x - 1, z)) pushFace(ci, Vec3(x0,y0,z0), Vec3(x0,y0,z1), Vec3(x0,y1,z1), Vec3(x0,y1,z0), Vec3(-1,0,0), 1.0f);
      if(!maze.isWall(x, z + 1)) pushFace(ci, Vec3(x0,y0,z1), Vec3(x1,y0,z1), Vec3(x1,y1,z1), Vec3(x0,y1,z1), Vec3(0,0,1), 1.0f);
      if(!maze.isWall(x, z - 1)) pushFace(ci, Vec3(x1,y0,z0), Vec3(x0,y0,z0), Vec3(x0,y1,z0), Vec3(x1,y1,z0), Vec3(0,0,-1), 1.0f);
    }
  for(int cz = 0; cz < ncz; cz++)
    for(int cx = 0; cx < ncx; cx++){
      int ci = cz * ncx + cx;
      if(verts[ci].empty()) continue;
      Chunk ch;
      ch.count = (int)verts[ci].size();
      ch.cells = cells[ci];
      float wx0 = cx * CH * CELL, wz0 = cz * CH * CELL;
      float wx1 = std::min((float)maze.W, (float)(cx * CH + CH)) * CELL;
      float wz1 = std::min((float)maze.H, (float)(cz * CH + CH)) * CELL;
      ch.center = Vec3((wx0 + wx1) * 0.5f, WALL_H * 0.5f, (wz0 + wz1) * 0.5f);
      ch.half = std::max(wx1 - wx0, wz1 - wz0) * 0.5f + 0.5f;
      glGenVertexArrays(1, &ch.vao);
      glGenBuffers(1, &ch.vbo);
      glBindVertexArray(ch.vao);
      glBindBuffer(GL_ARRAY_BUFFER, ch.vbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(ch.count * sizeof(Vertex)), verts[ci].data(), GL_STATIC_DRAW);
      glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
      glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(3 * sizeof(float)));
      glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(6 * sizeof(float)));
      glBindVertexArray(0);
      chunks.push_back(ch);
    }
  totalChunks = (int)chunks.size();

  // floor: one quad over the whole maze
  float fx0 = 0, fz0 = 0, fx1 = maze.W * CELL, fz1 = maze.H * CELL;
  std::vector<Vertex> fv;
  Vertex a{fx0,0,fz0, 0,1,0, 0,0}, b{fx1,0,fz0, 0,1,0, (float)maze.W,0}, c{fx1,0,fz1, 0,1,0, (float)maze.W,(float)maze.H}, d{fx0,0,fz1, 0,1,0, 0,(float)maze.H};
  fv.push_back(a); fv.push_back(b); fv.push_back(c); fv.push_back(a); fv.push_back(c); fv.push_back(d);
  if(!floorVao){ glGenVertexArrays(1, &floorVao); glGenBuffers(1, &floorVbo); }
  glBindVertexArray(floorVao);
  glBindBuffer(GL_ARRAY_BUFFER, floorVbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(fv.size() * sizeof(Vertex)), fv.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
  glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(3 * sizeof(float)));
  glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(6 * sizeof(float)));
  glBindVertexArray(0);
}

static bool losClear(const Maze& m, int x0, int z0, int x1, int z1){
  int dx = std::abs(x1 - x0), dz = std::abs(z1 - z0);
  int sx = x0 < x1 ? 1 : -1, sz = z0 < z1 ? 1 : -1;
  int err = dx - dz, x = x0, z = z0, guard = 0;
  while(guard++ < 512){
    if(x == x1 && z == z1) return true;
    if(!(x == x0 && z == z0) && m.isWall(x, z)) return false;
    int e2 = 2 * err;
    if(e2 > -dz){ err -= dz; x += sx; }
    if(e2 < dx){ err += dx; z += sz; }
  }
  return true;
}

void Game::toast(const char* text){
  // one line at a time, top right. The same message again bumps a counter on the line that is
  // already there (X2, X3 ...) instead of printing a second one, and a different message waits
  // its turn behind it, so a burst cannot fill the screen.
  for(auto& t : toasts){
    if(t.text == text){
      if(t.count < 99) t.count++;
      if(&t == &toasts.front()) t.t = 0.0f;      // restart the line that is on screen
      return;
    }
  }
  Toast nt; nt.text = text; nt.t = 0.0f; nt.count = 1;
  toasts.push_back(nt);
  while(toasts.size() > 6) toasts.erase(toasts.begin() + 1);   // never drop the one on screen
}

void Game::updateAtmosphere(float dt){
  // noise meter: shows how loud you were a moment ago
  noiseLevel = std::max(0.0f, noiseLevel - dt * 0.9f);
  if(g_shotNoise >= 0.0f) noiseLevel = g_shotNoise;   // a capture cannot walk, so it can hold a level
  updateRoomItems(dt);
  // danger: a hunter that can see you, or is hunting where you just were
  float dmax = 0.0f;
  for(auto& mn : monsters){
    float dx = mn.x - pos.x, dz = mn.z - pos.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    float near = clampf(1.0f - dist / 14.0f, 0.0f, 1.0f);
    float v = 0.0f;
    if(mn.state == 1) v = 0.55f + 0.45f * near;
    else if(mn.state == 2) v = 0.25f + 0.35f * near;
    else v = 0.10f * near;
    dmax = std::max(dmax, v);
  }
  if(enc.active) dmax = std::max(dmax, 0.85f);
  danger += (dmax - danger) * clampf(dt * 3.0f, 0.0f, 1.0f);
  if(!toasts.empty()) toasts.front().t += dt;   // only the line on screen runs down
  // ambient events: something creaks or drips somewhere in the maze
  ambT -= dt;
  if(ambT <= 0.0f){
    ambT = 6.0f + (frand()) * 11.0f;
    if(frand() < 0.55f) audio.creak(); else audio.drip();
  }
  // breathing is gone: no breath sound from you, and none from a hunter on the other side
  // of a vent. The cues stay in the mixer so nothing else has to change.
  breathT = 0.0f;
  monBreathT = 0.0f;
  // dust motes: they drift down and are recycled around you
  for(auto& m : motes){
    m.ph += dt * 0.6f;
    m.y -= m.vy * dt;
    m.x += std::sin(m.ph) * 0.05f * dt;
    if(m.y < 0.25f) m.y = 2.7f;
    float ddx = m.x - pos.x, ddz = m.z - pos.z;
    if(ddx * ddx + ddz * ddz > 81.0f){
      m.x = pos.x + (frand() - 0.5f) * 10.0f;
      m.z = pos.z + (frand() - 0.5f) * 10.0f;
      m.y = 0.4f + (frand()) * 2.2f;
    }
  }
  while(!toasts.empty() && toasts.front().t > 3.2f) toasts.erase(toasts.begin());
}

void Game::emitNoise(float x, float z, float radius){
  noiseLevel = std::max(noiseLevel, clampf(radius / 10.0f, 0.0f, 1.0f));
  const Diff& d = DIFFS[diffSel];
  for(auto& mn : monsters){
    if(mn.state == 1) continue;                 // already chasing, no need to investigate
    if(mn.blindT > 0.0f) continue;              // blind: it hears nothing until the flash wears off
    float dx = x - mn.x, dz = z - mn.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    float effective = radius * d.hear;
    if(dist > effective) continue;
    // a close noise is pinpointed, a distant one is only a guess
    float err = dist < 4.0f ? 0.3f : clampf(dist * 0.10f, 0.0f, 3.0f);
    float rx = (frand() * 2.0f - 1.0f) * err;
    float rz = (frand() * 2.0f - 1.0f) * err;
    int tx = (int)((x + rx) / CELL), tz = (int)((z + rz) / CELL);
    if(maze.isWall(tx, tz)){ tx = (int)(mn.x / CELL); tz = (int)(mn.z / CELL); }
    mn.lastSeenX = (tx + 0.5f) * CELL;
    mn.lastSeenZ = (tz + 0.5f) * CELL;
    mn.state = 2;
    mn.searchT = d.searchTime;
    mn.repathT = 0.0f;
    mn.pauseT = 0.0f;
    mn.searchPts = 0; mn.listenT = 0.55f;
    mn.searchAng = std::atan2(x - mn.x, z - mn.z);
  }
}

// Peeking slides the eye sideways; next to a wall that would put the eye inside the wall, and
// looking out from inside a solid cell is exactly what reads as "the culling is wrong": the
// wall you are standing in is never drawn, so the world drops out for that lean. Cap the slide
// so the eye always stays in an open cell.
// How far a point is from the nearest wall surface, in metres, measured to the face of the
// nearest solid cell. The cell test alone says only which cell you are in; this says how close
// the geometry actually is, which is what decides whether the near plane eats a wall.
float Game::wallGap(float x, float z){
  int cx = (int)std::floor(x / CELL), cz = (int)std::floor(z / CELL);
  float best = 1e9f;
  for(int dz = -1; dz <= 1; dz++)
    for(int dx = -1; dx <= 1; dx++){
      int gx = cx + dx, gz = cz + dz;
      if(gx < 0 || gz < 0 || gx >= maze.W || gz >= maze.H) continue;
      if(!maze.isWall(gx, gz)) continue;
      float x0 = (float)gx * CELL, x1 = x0 + CELL, z0 = (float)gz * CELL, z1 = z0 + CELL;
      float qx = std::max(std::max(x0 - x, x - x1), 0.0f);
      float qz = std::max(std::max(z0 - z, z - z1), 0.0f);
      float d = std::sqrt(qx * qx + qz * qz);
      if(d < best) best = d;
    }
  return best;
}

float Game::peekRoom(){
#ifdef NO_PEEK_CAP
  return 1.0f;                 // the old behaviour, kept only to shoot the before picture
#endif
  if(std::fabs(lean) < 0.001f) return 1.0f;
  float rx = std::cos(yaw), rz = -std::sin(yaw);
  float full = std::fabs(lean) * (hidden ? 0.34f : 0.62f);
  float sign = lean > 0 ? 1.0f : -1.0f;
  // Walk the slide back from the full lean until the eye is out of the wall AND a real standoff
  // clear of every wall face. Being out of the solid cell is not enough: a cell is three metres
  // wide, so the eye could sit two centimetres off a wall while technically in open space, and
  // the near plane clips anything closer than six, which opens a window straight through it.
  for(int i = 0; i <= 16; i++){
    float t = full * (1.0f - (float)i / 16.0f);
    float ex = pos.x + rx * sign * t, ez = pos.z + rz * sign * t;
    if(maze.isWall((int)(ex / CELL), (int)(ez / CELL))) continue;
    if(wallGap(ex, ez) >= EYE_CLEAR) return t / (full + 1e-6f);
  }
  return 0.0f;
}

void Game::updateVisibility(){
  // The set of drawn cells is a line-of-sight flood, and it has to be cast from the EYE, not
  // from the body: leaning round a corner with the peek keys moves the eye most of a metre
  // sideways, and casting from the body cell culled everything the lean had just revealed.
  int cx = (int)(pos.x / CELL), cz = (int)(pos.z / CELL);
  float off = lean * (hidden ? 0.34f : 0.62f) * peekRoom();
  float exf = pos.x + std::cos(yaw) * off, ezf = pos.z - std::sin(yaw) * off;
  int ecx = (int)(exf / CELL), ecz = (int)(ezf / CELL);
  if(ecx < 0) ecx = 0; if(ecz < 0) ecz = 0;
  if(ecx >= maze.W) ecx = maze.W - 1; if(ecz >= maze.H) ecz = maze.H - 1;
  if(cx == visCellX && cz == visCellZ && ecx == visEyeX && ecz == visEyeZ && !visible.empty()) return;
  visCellX = cx; visCellZ = cz; visEyeX = ecx; visEyeZ = ecz;
  visible.assign((size_t)maze.W * maze.H, 0);
  const int R = 9;   // fog distance in cells
  for(int pass = 0; pass < 2; pass++){
    int ox = pass == 0 ? cx : ecx, oz = pass == 0 ? cz : ecz;
    if(pass == 1 && ox == cx && oz == cz) break;      // no lean, no second flood
    for(int dz = -R; dz <= R; dz++)
      for(int dx = -R; dx <= R; dx++){
        if(dx * dx + dz * dz > R * R) continue;
        int x = ox + dx, z = oz + dz;
        if(x < 0 || z < 0 || x >= maze.W || z >= maze.H) continue;
        if(losClear(maze, ox, oz, x, z)) visible[maze.idx(x, z)] = 1;
      }
    visible[maze.idx(ox, oz)] = 1;
  }
}

// ---------------------------------------------------------------- step 3 wire format
static NetServer* g_netSrv = nullptr;
static NetClient* g_netCli = nullptr;

// ---------------------------------------------------------------- step 3 wire format
// every message is one WebSocket binary frame, first byte is the type
enum { NET_C_HELLO = 1, NET_H_WELCOME = 2, NET_C_INPUT = 3, NET_H_SNAP = 4, NET_H_BYE = 5,
       NET_C_USE = 6, NET_H_GRANT = 7 };
static const int NET_PROTO = 2;

static void netPut8(std::vector<unsigned char>& b, unsigned v){ b.push_back((unsigned char)(v & 255)); }
static void netPut32(std::vector<unsigned char>& b, unsigned v){ for(int i = 0; i < 4; i++) b.push_back((unsigned char)((v >> (i * 8)) & 255)); }
static void netPutF(std::vector<unsigned char>& b, float v){ unsigned u; std::memcpy(&u, &v, 4); netPut32(b, u); }
struct NetReader {
  const unsigned char* p; size_t n, i = 0; bool bad = false;
  NetReader(const std::vector<unsigned char>& v){ p = v.data(); n = v.size(); }
  unsigned u8(){ if(i + 1 > n){ bad = true; return 0; } return p[i++]; }
  unsigned u32(){ if(i + 4 > n){ bad = true; return 0; } unsigned v = 0; for(int k = 0; k < 4; k++) v |= ((unsigned)p[i + k]) << (k * 8); i += 4; return v; }
  float f32(){ unsigned u = u32(); float v; std::memcpy(&v, &u, 4); return v; }
};
static unsigned long long netHashBytes(unsigned long long h, const void* d, size_t n){
  const unsigned char* p = (const unsigned char*)d;
  for(size_t i = 0; i < n; i++){ h ^= p[i]; h *= 1099511628211ull; }
  return h;
}

void Game::updatePlayer(float dt){
  // in a session the client asks the host to change the world; it never does it itself
  auto netAsk = [&](unsigned kind, unsigned idx){
    if(!g_netCli || !netIsClient) return;
    std::vector<unsigned char> b;
    netPut8(b, NET_C_USE); netPut8(b, kind); netPut32(b, idx);
    g_netCli->send(b.data(), b.size());
    netUsesSent++;
  };
  // speeds match the web build: crouch 1.7, walk 3.3, run 5.6
  const float speed = 3.3f, sprint = 5.6f, crouchSpeed = 1.7f;
  bool dFwd = aDown(A_FWD), dBack = aDown(A_BACK);
  bool dLeft = aDown(A_LEFT), dRight = aDown(A_RIGHT);
  float fw = (dFwd ? 1.0f : 0.0f) - (dBack ? 1.0f : 0.0f);
  float strafe = (dRight ? 1.0f : 0.0f) - (dLeft ? 1.0f : 0.0f);
  // lean: peek keys slide and roll the camera a little
  float leanIn = (aDown(A_PEEK_R) ? 1.0f : 0.0f)
               - (aDown(A_PEEK_L) ? 1.0f : 0.0f);
  lean += (leanIn - lean) * clampf(dt * 9.0f, 0.0f, 1.0f);
  if(hidden){ fw = 0.0f; strafe = 0.0f; }
  bool wantCrouch = aDown(A_CROUCH);
  if(hidden) wantCrouch = true;
  crouching = wantCrouch;
  bool wantSprint = aDown(A_RUN) && !wantCrouch && fw > 0.0f;   // no stamina limit
  float sp = wantCrouch ? crouchSpeed : (wantSprint ? sprint : speed);
  if(boostT > 0.0f) sp *= 1.5f;                      // energy can: one minute at half again the pace
  if(!grounded) sp *= 0.7f;
  stamina = 1.0f;                     // there is no stamina limit any more
  // the body eases into and out of a walk instead of snapping to full speed: forward and
  // strafe input are smoothed with their own time constant, and the acceleration is capped
  {
    float ka = 1.0f - std::exp(-clampf(dt, 0.0f, 0.1f) * 7.0f);      // ~140 ms to reach speed
    moveF += (fw - moveF) * ka;
    moveS += (strafe - moveS) * ka;
    if(std::fabs(moveF) < 0.002f) moveF = 0.0f;
    if(std::fabs(moveS) < 0.002f) moveS = 0.0f;
  }
  float sy = std::sin(yaw), cy = std::cos(yaw);
  float vx = (-sy * moveF + cy * moveS) * sp * dt;
  float vz = (-cy * moveF - sy * moveS) * sp * dt;
  // axis-separated collision against the grid
  if(!solidAt(pos.x + vx + (vx > 0 ? PLAYER_R : -PLAYER_R), pos.z)) pos.x += vx;
  if(!solidAt(pos.x, pos.z + vz + (vz > 0 ? PLAYER_R : -PLAYER_R))) pos.z += vz;
  // jump and gravity; landing is loud
  float targetEye = hidden ? 0.30f : (crouching ? 1.05f : 1.62f);   // under a bed he is on the floor
  if(!grounded){
    vy -= 12.0f * dt;
    eyeY += vy * dt;
    if(eyeY <= targetEye){
      eyeY = targetEye; vy = 0.0f; grounded = true;
      landVel = -1.05f;                       // the landing dip
      emitNoise(pos.x, pos.z, NOISE_LAND);
    }
  } else {
    eyeY += (targetEye - eyeY) * clampf(dt * 6.0f, 0.0f, 1.0f);
  }
  if(aPressed(A_JUMP) && grounded && !hidden){
#ifdef MAZE_GLES2
    mazeGameLog("act: jump fired (key %d)", st.keys[A_JUMP]);
#endif
    vy = 4.6f; grounded = false;
    emitNoise(pos.x, pos.z, NOISE_JUMP);
  }
  pos.y = eyeY;
  // throw a can: it clatters where it lands and pulls the hunter there
  canCooldown = std::max(0.0f, canCooldown - dt);
  // the throw key uses whatever is in the selected slot
  if(aPressed(A_THROW) && canCooldown <= 0.0f && !hidden && inv[invSel] >= 0){
    int it = inv[invSel];
#ifdef MAZE_GLES2
    mazeGameLog("act: throw fired (key %d) item %d", st.keys[A_THROW], it);
#endif
    inv[invSel] = -1;
    canCooldown = 0.9f;
    if(it == IT_BATTERY){ battery = clampf(battery + 0.5f, 0.0f, 1.0f); toast("CHARGE TOPPED UP"); }
    else if(it == IT_ENERGY){ boostT = 60.0f; toast("ENERGY CAN: ONE MINUTE"); }   // his own legs, nobody else's business
    else if(it == IT_FLASH){ if(netIsClient) netAsk(4, 0); else useUltraFlash(); }
    else if(it == IT_BOTTLE && netIsClient){ netAsk(5, 0); }
    else if(it == IT_BOTTLE){
      float cp = std::cos(pitch);
      float fx = -std::sin(yaw) * cp, fy = std::sin(pitch), fz = -std::cos(yaw) * cp;
      Can c; c.kind = 1;
      c.x = pos.x + fx * 0.4f; c.z = pos.z + fz * 0.4f; c.y = eyeY - 0.15f;
      c.vx = fx * 9.0f; c.vy = 2.4f + fy * 3.0f; c.vz = fz * 9.0f;
      cans.push_back(c);
      toast("BOTTLE THROWN");
    }
    else if(it == IT_TIMER && netIsClient){ netAsk(6, 0); }
    else if(it == IT_TIMER){
      Can c; c.kind = 2; c.fuse = 30.0f;
      c.x = pos.x; c.z = pos.z; c.y = 0.07f; c.landed = true; c.t = 0.0f;
      cans.push_back(c);
      toast("EGG TIMER SET: 30 SECONDS");
    }
  }
  if(aPressed(A_THROW) && canCooldown <= 0.0f && !hidden && inv[invSel] < 0){
    canCooldown = 1.4f;
    float cp = std::cos(pitch);
    float fx = -std::sin(yaw) * cp, fy = std::sin(pitch), fz = -std::cos(yaw) * cp;
    Can c;
    c.x = pos.x + fx * 0.4f; c.z = pos.z + fz * 0.4f; c.y = eyeY - 0.15f;
    c.vx = fx * 8.5f; c.vy = 2.4f + fy * 3.0f; c.vz = fz * 8.5f;
    cans.push_back(c);
  }
  for(auto& c : cans){
    if(c.landed){
      c.t += dt;
      if(c.kind == 2){
        c.fuse -= dt;
        if(c.fuse <= 0.0f && c.t < 40.0f){
          emitNoise(c.x, c.z, 16.0f);
          audio.ring();                    // the timer going off, 1.6 s of bell
          CrashLog::note("egg timer rang at %.1f,%.1f", c.x, c.z);
          toast("THE EGG TIMER IS RINGING");
          c.fuse = 1e9f;
        }
      }
      continue;
    }
    c.vy -= 14.0f * dt;
    float nx = c.x + c.vx * dt, nz = c.z + c.vz * dt;
    if(!solidAt(nx, nz)){ c.x = nx; c.z = nz; }
    else { c.vx *= -0.35f; c.vz *= -0.35f; }
    c.y += c.vy * dt;
    c.spin += dt * 9.0f;
    if(c.y <= 0.07f){
      c.landed = true; c.y = 0.07f; c.t = 0.0f;
      audio.clatter();
      emitNoise(c.x, c.z, c.kind == 1 ? 14.0f : NOISE_DROP);
    }
  }
  cans.erase(std::remove_if(cans.begin(), cans.end(), [](const Can& c){ return c.landed && c.t > 5.0f && c.kind != 2; }), cans.end());

  // camera: the mouse sets an aim point and the view eases onto it, like a camera on a
  // gimbal instead of the view being welded to the mouse. Small moves read as a slow settle,
  // big flicks still land quickly because the easing is exponential.
  // C held: the view narrows to about 2.2x and the mouse slows with it, so zoomed aim stays steady
  {
    bool wantZoom = aDown(A_ZOOM) && !noteOpen && !hidden;
    if(zoomHold >= 0.0f) zoomT = zoomHold;
    float zPrev = zoomT;
    // a lens, not a snap: 1.10 s out to 2.2x and 0.90 s back, which is about the length of
    // the recorded motor run that plays with it
    if(zoomHold < 0.0f) zoomT = clampf(zoomT + (wantZoom ? (1.0f / 1.10f) : -(1.0f / 0.90f)) * dt, 0.0f, 1.0f);
    if(zPrev <= 0.0f && zoomT > 0.0f) audio.zoom();          // the lens starts running out
    if(zPrev >= 1.0f && zoomT < 1.0f) audio.zoom();          // and back in again
    effFov = st.fov / (1.0f + 1.35f * zoomT);
    if(boostT > 0.0f) boostT = std::max(0.0f, boostT - dt);
    if(flashT > 0.0f){
      if(g_flashHold >= 0.0f) flashT = std::max(0.0f, flashDur - g_flashHold);
      else flashT = std::max(0.0f, flashT - dt);
    }
  }
  float msens = 0.0026f * (st.sens / 100.0f) / (1.0f + 1.35f * zoomT);   // zoomed in, the mouse slows down with the view
  if(std::fabs(aimYaw - yaw) > 0.60f) aimYaw = yaw;          // something set yaw directly: resync
  if(std::fabs(aimPitch - pitch) > 0.60f) aimPitch = pitch;
  aimYaw -= (float)p->in.dx * msens;
  aimPitch = clampf(aimPitch - (float)p->in.dy * msens * (st.invertY ? -1.0f : 1.0f), -1.35f, 1.35f);
  {
    float k = 1.0f - std::exp(-clampf((float)p->dt, 0.0f, 0.1f) * 16.0f);   // ~60 ms to settle, the old feel
    float dy = aimYaw - yaw;
    while(dy > 3.14159265f) dy -= 6.2831853f;
    while(dy < -3.14159265f) dy += 6.2831853f;
    yaw += dy * k;
    pitch += (aimPitch - pitch) * k;
  }
  if(aPressed(A_FLASH)){
#ifdef MAZE_GLES2
    mazeGameLog("act: flashlight fired (key %d) -> %s", st.keys[A_FLASH], torchOn ? "off" : "on");
#endif
    torchOn = !torchOn;
  }
  if(p->in.pressed[KEY_M]) audio.toggleMute();
  float moved = std::sqrt(vx * vx + vz * vz) / std::max(dt, 1e-4f);
  // head bob: a step curve per state, driven by distance walked rather than by time, so it
  // stays in step when you slow down, and it settles when you stop
  {
    float moving = (std::fabs(fw) + std::fabs(strafe) > 0.01f) ? 1.0f : 0.0f;
    bool on = st.bob && moving > 0.5f && !hidden;
    if(on){
      float rate = wantCrouch ? 5.6f : (wantSprint ? 10.2f : 7.6f);
      bobPhase += dt * rate;
      float amp = wantCrouch ? 0.010f : (wantSprint ? 0.038f : 0.020f);
      float tgtY = std::sin(bobPhase * 2.0f) * amp;               // two dips per stride
      float tgtX = std::cos(bobPhase) * amp * 0.62f;              // weight shifting side to side
      float tgtR = std::cos(bobPhase) * (wantSprint ? 0.017f : 0.009f);
      bobY += (tgtY - bobY) * clampf(dt * 7.0f, 0.0f, 1.0f);
      bobX += (tgtX - bobX) * clampf(dt * 6.0f, 0.0f, 1.0f);
      bobRoll += (tgtR - bobRoll) * clampf(dt * 5.0f, 0.0f, 1.0f);
    } else {
      bobY += (0.0f - bobY) * clampf(dt * 4.5f, 0.0f, 1.0f);
      bobX += (0.0f - bobX) * clampf(dt * 4.5f, 0.0f, 1.0f);
      bobRoll += (0.0f - bobRoll) * clampf(dt * 4.5f, 0.0f, 1.0f);
    }
    bobOff = bobY;
    // landing: a spring dip that overshoots once and settles
    if(landVel != 0.0f || landDip != 0.0f){
      landVel += (-landDip * 110.0f - landVel * 15.0f) * dt;
      landDip += landVel * dt;
      if(std::fabs(landDip) < 0.0015f && std::fabs(landVel) < 0.02f){ landDip = 0.0f; landVel = 0.0f; }
    }
  }
  if(moved > 0.5f && !hidden){
    stepT -= dt;
    if(stepT <= 0.0f){
      stepT = wantSprint ? 0.31f : (crouching ? 0.62f : 0.46f);
      audio.footstep(crouching ? 2 : (wantSprint ? 1 : 0), moved);   // his own step, pitched to his speed
      emitNoise(pos.x, pos.z, crouching ? NOISE_CROUCH : (wantSprint ? NOISE_RUN : NOISE_WALK));
    }
  } else stepT = 0.0f;
  // notes on the floor and the keypad by the door
  nearNote = -1; nearNoteD = 1e9f;
  for(int i = 0; i < (int)notes.size(); i++){
    float ndx = notes[i].x - pos.x, ndz = notes[i].z - pos.z;
    float dd = std::sqrt(ndx * ndx + ndz * ndz);
    if(dd < 1.9f && dd < nearNoteD){ nearNoteD = dd; nearNote = i; }
  }
  {
    float ddx = doorX - pos.x, ddz = doorZ - pos.z;
    nearDoor = std::sqrt(ddx * ddx + ddz * ddz) < 2.4f;
  }
  // vents: hide from the hunters while inside one
  nearVent = false;
  for(auto& v : vents){
    float vdx = v.x - pos.x, vdz = v.z - pos.z;
    if(vdx * vdx + vdz * vdz > 1.25f * 1.25f) continue;
    int vc = maze.idx((int)(v.x / CELL), (int)(v.z / CELL));
    if(vc < 0 || vc >= (int)visible.size() || !visible[vc]) continue;
    nearVent = true;
    break;
  }
  if(hidden){
    float hdx = pos.x - hideX, hdz = pos.z - hideZ;
    if(hdx * hdx + hdz * hdz > 1.6f * 1.6f) hidden = false;   // the bed is gone or he is not in it
  }
  // what the crosshair is on: a key or a battery you can pick up
  lookKey = -1; lookBatt = -1;
  {
    float bestD = 1e9f;
    for(int i = 0; i < (int)keys.size(); i++){
      if(keys[i].taken) continue;
      float kdx = keys[i].x - pos.x, kdz = keys[i].z - pos.z;
      float dd = std::sqrt(kdx * kdx + kdz * kdz);
      if(dd > 2.6f || dd >= bestD) continue;
      if(!aimedAt(keys[i].x, keys[i].z, 0.975f)) continue;
      bestD = dd; lookKey = i;
    }
    bestD = 1e9f;
    for(int i = 0; i < (int)batteries.size(); i++){
      if(batteries[i].taken) continue;
      float bdx = batteries[i].x - pos.x, bdz = batteries[i].z - pos.z;
      float dd = std::sqrt(bdx * bdx + bdz * bdz);
      if(dd > 2.6f || dd >= bestD) continue;
      if(!aimedAt(batteries[i].x, batteries[i].z, 0.975f)) continue;
      bestD = dd; lookBatt = i;
    }
  }
  // pick a slot: 1 to 4, or the wheel
  if(aPressed(A_SLOT1)) invSel = 0;
  if(aPressed(A_SLOT2)) invSel = 1;
  if(aPressed(A_SLOT3)) invSel = 2;
  if(aPressed(A_SLOT4)) invSel = 3;
  if(p->in.wheel != 0){ invSel = (invSel + (p->in.wheel > 0 ? 1 : 3)) & 3; }
  // what the crosshair is on: a dropped item you can pick up
  lookItem = -1;
  {
    float bestD = 1e9f;
    for(int i = 0; i < (int)roomItems.size(); i++){
      if(roomItems[i].taken) continue;
      float dx = roomItems[i].x - pos.x, dz = roomItems[i].z - pos.z;
      float dd = std::sqrt(dx * dx + dz * dz);
      if(roomItems[i].open) continue;
      if(roomItems[i].type == 4) continue;          // a bed is not a drawer
      if(dd > 2.2f || dd >= bestD) continue;
      if(!aimedAt(roomItems[i].x, roomItems[i].z, 0.95f)) continue;
      bestD = dd; lookItem = i;
    }
  }
  // the nearest bed the crosshair is on: crouch and use it to get under
  lookBed = -1;
  {
    float bestD = 1e9f;
    for(int i = 0; i < (int)roomItems.size(); i++){
      if(roomItems[i].type != 4) continue;
      float dx = roomItems[i].x - pos.x, dz = roomItems[i].z - pos.z;
      float dd = std::sqrt(dx * dx + dz * dz);
      if(dd > 2.4f || dd >= bestD) continue;
      if(!aimedAt(roomItems[i].x, roomItems[i].z, 0.93f)) continue;
      bestD = dd; lookBed = i;
    }
  }
  bool interactNow = aPressed(A_INTERACT);
#ifdef MAZE_GLES2
  if(interactNow) mazeGameLog("act: interact fired (key %d) item %d bed %d hidden %d", st.keys[A_INTERACT], lookItem, lookBed, (int)hidden);
#endif

  if(interactNow && hidden && !enc.active){
    // slide back out from under it: the same noise as going in, and he is on his feet in the open
    hidden = false;
    emitNoise(pos.x, pos.z, 5.0f);
    toast("YOU SLIP OUT FROM UNDER IT");
  } else if(interactNow && !enc.active && !hidden && lookBed >= 0){
    // one left click on the bed, standing or crouched: no crouch step in the way
    hidden = true;
    hideX = roomItems[lookBed].x; hideZ = roomItems[lookBed].z;
    pos.x = hideX; pos.z = hideZ;
    emitNoise(pos.x, pos.z, 5.0f);            // the frame knocks against the wall
#ifdef MAZE_GLES2
    toast("UNDER THE BED - USE TO COME OUT");
#else
    toast("UNDER THE BED - CLICK TO COME OUT");
#endif
  } else if(interactNow && !enc.active && !hidden && nearNote >= 0 && aimedAt(notes[nearNote].x, notes[nearNote].z, 0.966f)){
    noteIdx = nearNote; noteOpen = true;
  } else if(interactNow && !enc.active && !hidden && nearDoor && keysTaken >= keysNeeded && !doorOpen && aimedAt(doorX, doorZ, 0.966f)){
    if(netIsClient){ netAsk(3, 0); }
    else { doorOpen = true; doorAnim = 0.0f; audio.door(); toast("THE DOOR IS OPEN"); }
  } else if(interactNow && !enc.active && !hidden && nearDoor && invKeys > 0 && keysTaken < keysNeeded && !doorOpen && !inserting && aimedAt(doorX, doorZ, 0.966f)){
    // one key at a time: the flight has to finish before the next one leaves your hand
    if(netIsClient) netAsk(3, 0);
    else { invKeys--; inserting = true; insT = 0.0f; audio.key(); }
  } else if(interactNow && !enc.active && !hidden && lookKey >= 0){
    if(netIsClient){ netAsk(1, (unsigned)lookKey); }
    else { keys[lookKey].taken = true; invKeys++; audio.key(); toast("KEY TAKEN"); }
  } else if(interactNow && !enc.active && !hidden && lookBatt >= 0){
    batteries[lookBatt].taken = true; invBatteries++;
    audio.key();
    toast("BATTERY TAKEN");
  } else if(interactNow && !enc.active && !hidden && lookItem >= 0){
    searchIdx = lookItem; searchT = 0.0f; searchX = pos.x; searchZ = pos.z;
    CrashLog::doing("search started idx=%d kind=%d", searchIdx, roomItems[searchIdx].kind);
  }
  if(searchIdx >= 0){
    bool gone = searchIdx >= (int)roomItems.size() || roomItems[searchIdx].open || roomItems[searchIdx].taken;
    float mvx = pos.x - searchX, mvz = pos.z - searchZ;
    if(gone || mvx * mvx + mvz * mvz > 0.36f){ searchIdx = -1; searchT = 0.0f; }
    else {
      searchT += (float)p->dt;
      if(searchT >= 1.2f){
        emitNoise(roomItems[searchIdx].x, roomItems[searchIdx].z, 5.0f);
        if(netIsClient) netAsk(2, (unsigned)searchIdx);   // the host decides whether that drawer opens
        else takeRoomItem(searchIdx);     // opens the piece only if it can hand the item over
        searchIdx = -1; searchT = 0.0f;
      }
    }
  } else if(interactNow && nearVent && !enc.active && aimedAtNearestVent()){
    hidden = !hidden;
    emitNoise(pos.x, pos.z, 5.0f);          // the vent grille rattles
    if(hidden){
      // sit inside the vent: the camera moves onto the vent itself
      float bestD = 1e9f;
      for(auto& v : vents){
        float vdx = v.x - pos.x, vdz = v.z - pos.z;
        float dd = vdx * vdx + vdz * vdz;
        if(dd < bestD){ bestD = dd; hideX = v.x; hideZ = v.z; }
      }
      pos.x = hideX; pos.z = hideZ;
    }
  }
  if(hidden){
    // pressed into the vent: low, narrow view that leans through the grille
    pos.x = hideX; pos.z = hideZ;
    eyeY += (0.30f - eyeY) * clampf(dt * 10.0f, 0.0f, 1.0f);
    pos.y = eyeY;
    crouching = true;
  }
  battery = clampf(battery + (torchOn ? -0.006f : 0.002f) * dt, 0.0f, 1.0f);
  if(g_shotBattery >= 0.0f) battery = clampf(g_shotBattery, 0.0f, 1.0f);   // capture hook: hold the charge
  if(battery <= 0.0f && torchOn){ torchOn = false; toast("THE TORCH IS DEAD"); }
  // the shut gate seals the opening: it is a slab across the doorway, not a picture of one
  if(!doorOpen){
    float dc = std::cos(doorYaw), ds = std::sin(doorYaw);
    float axx = dc, axz = -ds, azx = ds, azz = dc;   // the door's local X and Z axes in world
    float dx2 = pos.x - doorX, dz2 = pos.z - doorZ;
    float lx2 = dx2 * axx + dz2 * axz, lz2 = dx2 * azx + dz2 * azz;
    if(std::fabs(lx2) < 1.16f && std::fabs(lz2) < 0.12f){
      float side = (doorSide != 0.0f) ? doorSide : ((lz2 >= 0.0f) ? 1.0f : -1.0f);
      float push = side * 0.12f - lz2;
      pos.x += azx * push; pos.z += azz * push;
    } else {
      doorSide = (lz2 >= 0.0f) ? 1.0f : -1.0f;
    }
  }
  timeSec += dt;
  updateVisibility();
}

// pick a floor cell a short walk from (tx,tz) that can see it: used by the screenshot cameras
static bool standOffCell(const Maze& m, int tx, int tz, int prefer, float& ox, float& oz){
  int W = m.W, H = m.H;
  if(tx < 0 || tz < 0 || tx >= W || tz >= H) return false;
  std::vector<int> dist((size_t)(W * H), -1);
  std::vector<int> q;
  q.push_back(tz * W + tx); dist[(size_t)(tz * W + tx)] = 0;
  for(size_t qi = 0; qi < q.size(); qi++){
    int c = q[qi], cx = c % W, cz = c / W;
    if(dist[(size_t)c] >= 6) continue;
    static const int nbx[4] = { 1, -1, 0, 0 }, nbz[4] = { 0, 0, 1, -1 };
    for(int k = 0; k < 4; k++){
      int nx = cx + nbx[k], nz = cz + nbz[k];
      if(nx < 0 || nz < 0 || nx >= W || nz >= H) continue;
      if(m.isWall(nx, nz)) continue;
      int ni = nz * W + nx;
      if(dist[(size_t)ni] >= 0) continue;
      dist[(size_t)ni] = dist[(size_t)c] + 1;
      q.push_back(ni);
    }
  }
  float best = -1e9f; bool found = false;
  for(size_t c = 0; c < dist.size(); c++){
    int d = dist[c];
    if(d < 1) continue;
    int cx = (int)(c % (size_t)W), cz = (int)(c / (size_t)W);
    if(!losClear(m, cx, cz, tx, tz)) continue;
    float score = -std::fabs((float)d - (float)prefer);
    if(score > best){ best = score; found = true; ox = (cx + 0.5f) * CELL; oz = (cz + 0.5f) * CELL; }
  }
  return found;
}

static Mat4 modelForRot(float x, float y, float z, float s, float yaw){
  float c = std::cos(yaw), sn = std::sin(yaw);
  Mat4 m;
  m.m[0] = s * c;  m.m[2] = -s * sn;
  m.m[5] = s;
  m.m[8] = s * sn; m.m[10] = s * c;
  m.m[12] = x; m.m[13] = y; m.m[14] = z;
  return m;
}

static Mat4 matT(float x, float y, float z){ Mat4 m; m.m[12] = x; m.m[13] = y; m.m[14] = z; return m; }
static Mat4 matRy(float a){ Mat4 m; float c = std::cos(a), s = std::sin(a); m.m[0] = c; m.m[2] = -s; m.m[8] = s; m.m[10] = c; return m; }
static Mat4 matRx(float a){ Mat4 m; float c = std::cos(a), s = std::sin(a); m.m[5] = c; m.m[6] = s; m.m[9] = -s; m.m[10] = c; return m; }
static Mat4 matS(float s){ Mat4 m; m.m[0] = m.m[5] = m.m[10] = s; return m; }

Mat4 Game::modelFor(float x, float y, float z, float sx, float sy, float sz){
  Mat4 m;
  m.m[0] = sx; m.m[5] = sy; m.m[10] = sz;
  m.m[12] = x; m.m[13] = y; m.m[14] = z;
  return m;
}

void Game::startEncounter(){
  const Diff& d = DIFFS[diffSel];
  enc = Encounter();
  enc.active = true;
  enc.total = d.breathTime;
  enc.phaseT = 2.0f;              // the first moment is safe
  enc.breath = 100.0f;
  enc.susp = 0.0f;
  enc.closetX = hideX; enc.closetZ = hideZ;
  toast("IT KNOWS YOU ARE IN THERE");
}

void Game::updateEncounter(float dt){
  enc.t += dt;
  enc.holding = aDown(A_JUMP);   // hold breath on the jump key, as the web build does
  enc.phaseT -= dt;
  if(enc.phaseT <= 0.0f){
    if(!enc.listening){
      enc.listening = true;
      enc.phaseT = 2.0f + (frand()) * 1.4f + enc.t / enc.total * 1.5f;
    } else {
      enc.listening = false;
      float base = 2.0f + (frand()) * 1.4f - enc.t / enc.total * 1.6f;
      enc.phaseT = std::max(1.1f, base);
    }
  }
  if(enc.holding){
    enc.breath -= dt * 17.0f;
    if(enc.breath <= 0.0f){
      enc.breath = 60.0f;             // forced gasp
      enc.susp += 34.0f;
      emitNoise(hideX, hideZ, 2.0f);
    }
  } else {
    enc.breath = std::min(100.0f, enc.breath + dt * 30.0f);
    if(enc.listening) enc.susp += dt * 26.0f;
  }
  if(!enc.listening) enc.susp = std::max(0.0f, enc.susp - dt * 16.0f);

  if(enc.susp >= 100.0f){
    enc.active = false; enc.done = true;
    hidden = false;
    state = 5; endSel = 0; audio.lose();
    return;
  }
  if(enc.t >= enc.total){
    enc.active = false; enc.done = true;
    // it loses interest and shuffles off to the far side of the maze
    for(auto& mn : monsters){
      mn.state = 0; mn.pauseT = 4.0f;
      int tx = 1 + randi(maze.W - 2), tz = 1 + randi(maze.H - 2);
      for(int tries = 0; tries < 200 && maze.isWall(tx, tz); tries++){ tx = 1 + randi(maze.W - 2); tz = 1 + randi(maze.H - 2); }
      bfsPath(maze, (int)(mn.x / CELL), (int)(mn.z / CELL), tx, tz, mn.path);
      mn.pathI = 0;
    }
    toast("IT LOSES INTEREST AND SHUFFLES AWAY");
  }
}



void Game::netBuildFromHost(unsigned int seed, int diff){
  netWorldSeed = seed;
  netWorldDiff = diff;
  diffSel = diff;
  runSeed = seed;
  buildWorld(seed);                 // same generator, same seed, same maze and same loot
  startRun(true);
  loadT = 0.0f;
  state = 1;                        // welcomed means the host's run is the one being played
  netBuildHash = netWorldHash();
}

unsigned long long Game::netWorldHash(){
  unsigned long long h = 1469598103934665603ull;
  h = netHashBytes(h, maze.grid.data(), maze.grid.size());
  for(auto& r : roomItems){ float v[2] = { r.x, r.z }; h = netHashBytes(h, v, sizeof v); }
  return h;
}

unsigned long long Game::netItemHash(){
  unsigned long long h = 1469598103934665603ull;
  for(auto& r : roomItems){ float v[4] = { r.x, r.z, (float)r.kind, (float)r.type }; h = netHashBytes(h, v, sizeof v); }
  return h;
}
unsigned long long Game::netMonsterHash(){
  unsigned long long h = 1469598103934665603ull;
  for(auto& m : monsters){ float v[3] = { m.x, m.z, (float)m.kind }; h = netHashBytes(h, v, sizeof v); }
  return h;
}

// the host is the only one that moves a body: the same wall collision the local player uses
void Game::netMoveRemote(RemotePlayer& rp, float dt){
  float sp = (rp.flags & 16) ? 1.7f : ((rp.flags & 32) ? 5.6f : 3.3f);
  float fw = ((rp.flags & 1) ? 1.0f : 0.0f) - ((rp.flags & 2) ? 1.0f : 0.0f);
  float stf = ((rp.flags & 8) ? 1.0f : 0.0f) - ((rp.flags & 4) ? 1.0f : 0.0f);
  if(fw == 0.0f && stf == 0.0f) return;
  float sy = std::sin(rp.yaw), cy = std::cos(rp.yaw);
  float vx = (-sy * fw + cy * stf) * sp * dt;
  float vz = (-cy * fw - sy * stf) * sp * dt;
  float ox = rp.x, oz = rp.z;
  if(!solidAt(rp.x + vx + (vx > 0 ? PLAYER_R : -PLAYER_R), rp.z)) rp.x += vx;
  if(!solidAt(rp.x, rp.z + vz + (vz > 0 ? PLAYER_R : -PLAYER_R))) rp.z += vz;
  netRemoteTravelled += std::sqrt((rp.x - ox) * (rp.x - ox) + (rp.z - oz) * (rp.z - oz));
}

// keep one view per remote player: carry the animation clock across snapshots and work out whether the
// body is walking, from how far it moved since the last one (the host sends 20 snapshots a second)
void Game::netSyncRemoteViews(float dt){
  for(auto& rp : remotes){
    RemoteView* v = nullptr;
    for(auto& q : remoteViews) if(q.id == rp.id) v = &q;
    if(!v){
      RemoteView nv; nv.id = rp.id; nv.x = rp.x; nv.z = rp.z; nv.yaw = rp.yaw;
      remoteViews.push_back(nv);
      v = &remoteViews.back();
    }
    float dx = rp.x - v->x, dz = rp.z - v->z;
    float d = std::sqrt(dx * dx + dz * dz);
    v->speed = d * 20.0f;
    v->moving = d > 0.02f;
    v->x = rp.x; v->z = rp.z; v->yaw = rp.yaw;
    v->animT += dt;
    if(v->animT > 3600.0f) v->animT = 0.0f;
  }
  for(size_t i = remoteViews.size(); i-- > 0;){
    bool still = false;
    for(auto& rp : remotes) if(rp.id == remoteViews[i].id) still = true;
    if(!still) remoteViews.erase(remoteViews.begin() + (long)i);
  }
}

void Game::netStep(float dt){
  netClock += dt;
  // ---------- host: take input from clients, send one snapshot at 20 Hz
  if(netIsHost && g_netSrv && g_netSrv->listening()){
    for(auto& c : g_netSrv->conns){
      while(!c.inbox.empty()){
        std::vector<unsigned char> m = std::move(c.inbox.front());
        c.inbox.erase(c.inbox.begin());
        if(m.empty()) continue;
        NetReader r(m);
        unsigned type = r.u8();
        if(type == NET_C_HELLO){
          unsigned ver = r.u8();
          unsigned rl = r.u8();
          std::string room;
          for(unsigned k = 0; k < rl && !r.bad; k++) room.push_back((char)r.u8());
          unsigned nl = r.u8();
          std::string name;
          for(unsigned k = 0; k < nl && !r.bad; k++) name.push_back((char)r.u8());
          if(ver != NET_PROTO || room != netRoom){
            std::vector<unsigned char> bye; netPut8(bye, NET_H_BYE);
            g_netSrv->send((int)(&c - &g_netSrv->conns[0]), bye.data(), bye.size());
            fprintf(stderr, "net: rejected client (%s) room '%s'\n", ver != NET_PROTO ? "version" : "room code", room.c_str());
            continue;
          }
          std::vector<unsigned char> w;
          netPut8(w, NET_H_WELCOME);
          netPut8(w, NET_PROTO);
          netPut8(w, (unsigned)c.id);
          netPut32(w, netWorldSeed);
          netPut8(w, (unsigned)netWorldDiff);
          { std::string hn = netPlayerName.empty() ? std::string("PLAYER") : netPlayerName;
            if(hn.size() > 40) hn.resize(40);
            netPut8(w, (unsigned)hn.size());
            for(char ch : hn) netPut8(w, (unsigned char)ch); }
          g_netSrv->send((int)(&c - &g_netSrv->conns[0]), w.data(), w.size());
          netWelcomed++;
          {
            RemotePlayer rp; rp.id = c.id;
            rp.x = pos.x + 0.9f; rp.z = pos.z; rp.yaw = yaw;
            // spawn him down an open corridor with a clear line to the host, never inside a wall
            {
              static const float ox[4] = { 1.0f, -1.0f, 0.0f, 0.0f }, oz[4] = { 0.0f, 0.0f, 1.0f, -1.0f };
              bool placed = false;
              for(int k = 0; k < 4 && !placed; k++)
                for(float d = 3.0f; d >= 1.2f && !placed; d -= 0.6f){
                  bool clear = true;
                  for(float t = 0.3f; t <= d + 0.01f && clear; t += 0.3f)
                    if(solidAt(pos.x + ox[k] * t, pos.z + oz[k] * t)) clear = false;
                  if(clear){ rp.x = pos.x + ox[k] * d; rp.z = pos.z + oz[k] * d; placed = true; }
                }
              if(!placed){ rp.x = pos.x; rp.z = pos.z; }
            }
            remotes.push_back(rp);
          }
          remotes.back().name = name.empty() ? std::string("PLAYER") : name;
          netPeerName = remotes.back().name;
          fprintf(stderr, "net: client %d joined room '%s' as player %d named '%s' at %.2f,%.2f\n", c.id, netRoom.c_str(), c.id, remotes.back().name.c_str(), remotes.back().x, remotes.back().z);
        } else if(type == NET_C_USE){
          // a client never changes the world itself: it asks, and the host decides
          unsigned kind = r.u8();
          unsigned idx = r.u32();
          if(r.bad) continue;
          RemotePlayer* rp = nullptr;
          for(auto& q : remotes) if(q.id == c.id) rp = &q;
          if(!rp) continue;
          int ci = (int)(&c - &g_netSrv->conns[0]);
          auto near = [&](float x, float z, float lim){
            float dx = x - rp->x, dz = z - rp->z;
            return dx * dx + dz * dz <= lim * lim;
          };
          bool ok = false;
          const char* why = "out of range";
          if(kind == 1){
            if(idx < keys.size() && !keys[idx].taken && near(keys[idx].x, keys[idx].z, 2.6f)){
              keys[idx].taken = true; rp->invKeys++; ok = true;
            } else why = (idx < keys.size() && keys[idx].taken) ? "key already taken" : "out of range";
          } else if(kind == 2){
            if(idx < roomItems.size() && !roomItems[idx].taken && !roomItems[idx].open && near(roomItems[idx].x, roomItems[idx].z, 2.4f)){
              int got = roomItems[idx].kind;
              roomItems[idx].taken = true; roomItems[idx].open = true; ok = true;
              if(got >= 0){                       // the item goes to the player who searched, not to the host
                std::vector<unsigned char> g; netPut8(g, NET_H_GRANT); netPut8(g, (unsigned)got);
                g_netSrv->send(ci, g.data(), g.size()); netGrants++;
              }
            } else why = "drawer already empty or out of range";
          } else if(kind == 4){
            // ultra flash: blind every hunter near the player who used it
            int hit = 0;
            for(auto& mn : monsters){
              float mdx = mn.x - rp->x, mdz = mn.z - rp->z;
              if(mdx * mdx + mdz * mdz < 18.0f * 18.0f){
                mn.blindT = 5.0f; mn.state = 3; mn.unseenT = 0.0f; mn.searchT = 0.0f;
                mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1; mn.listenT = 0.0f; mn.pauseT = 0.0f;
                hit++;
              }
            }
            flashT = flashDur; audio.flashBurst();
            netBlinded += hit;
            ok = true;
            fprintf(stderr, "net: flash from player %d blinded %d hunter(s)\n", rp->id, hit);
          } else if(kind == 5 || kind == 6){
            // a thrown bottle or a set egg timer: the noise it makes is the host's to place
            Can cn;
            cn.kind = (kind == 5) ? 1 : 2;
            if(kind == 5){
              float cp = std::cos(-0.1f);
              float fx = -std::sin(rp->yaw) * cp, fz = -std::cos(rp->yaw) * cp;
              cn.x = rp->x + fx * 0.4f; cn.z = rp->z + fz * 0.4f; cn.y = 1.45f;
              cn.vx = fx * 9.0f; cn.vy = 2.4f; cn.vz = fz * 9.0f;
            } else {
              cn.x = rp->x; cn.z = rp->z; cn.y = 0.07f; cn.landed = true; cn.t = 0.0f; cn.fuse = 30.0f;
            }
            cans.push_back(cn); netCans++;
            ok = true;
            fprintf(stderr, "net: player %d %s\n", rp->id, kind == 5 ? "threw a bottle" : "set an egg timer");
          } else if(kind == 3){
            if(rp->invKeys > 0 && keysTaken < keysNeeded){
              rp->invKeys--; keysTaken++; ok = true;
              if(keysTaken >= keysNeeded){ doorOpen = true; doorAnim = 0.0f; audio.door(); }
            } else why = "no key in hand";
          }
          if(ok) netUsesOk++; else netUsesRefused++;
          fprintf(stderr, "net: use %s kind=%u idx=%u%s%s\n", ok ? "ok" : "refused", kind, idx, ok ? "" : " reason=", ok ? "" : why);
        } else if(type == NET_C_INPUT){
          r.u8();                                  // seq
          unsigned char fl = (unsigned char)r.u8();
          float yaw = r.f32();
          r.f32(); r.f32();                        // the client's own guess, kept only to measure drift
          if(r.bad) continue;
          bool found = false;
          for(auto& rp : remotes) if(rp.id == c.id){ rp.flags = fl; rp.yaw = yaw; found = true; }
          if(!found){ RemotePlayer rp; rp.id = c.id; rp.x = pos.x; rp.z = pos.z; rp.yaw = yaw; rp.flags = fl; remotes.push_back(rp); }
        }
      }
    }
    for(auto& rp : remotes) netMoveRemote(rp, dt);
    netSyncRemoteViews(dt);
    if(netClock >= netSnapT){
      netSnapT = netClock + 0.05;                 // 20 Hz
      std::vector<unsigned char> b;
      netPut8(b, NET_H_SNAP);
      netPut32(b, netTick);
      netPut8(b, (unsigned)(remotes.size() + 1));
      netPut8(b, 0); netPutF(b, pos.x); netPutF(b, pos.z); netPutF(b, yaw);
      netPut8(b, (crouching ? 1u : 0u) | (hidden ? 2u : 0u) | (state == 5 ? 4u : 0u));
      for(auto& rp : remotes){ netPut8(b, (unsigned)rp.id); netPutF(b, rp.x); netPutF(b, rp.z); netPutF(b, rp.yaw); netPut8(b, (unsigned)(rp.flags | (rp.caught ? 4u : 0u))); }
      netPut8(b, (unsigned)monsters.size());
      for(auto& mn : monsters){
        netPut8(b, (unsigned)mn.kind); netPutF(b, mn.x); netPutF(b, mn.z); netPutF(b, mn.yaw);
        netPut8(b, (unsigned)mn.state); netPutF(b, mn.animT);
      }
      netPut8(b, (unsigned)((doorOpen ? 1u : 0u) | (keysTaken >= keysNeeded ? 2u : 0u)));
      {
        // the world state both players share: which keys are in the lock, and which drawers are
        // already open or empty. The host is the only one that decides any of it.
        unsigned km = 0;
        for(size_t i = 0; i < keys.size() && i < 32; i++) if(keys[i].taken) km |= (1u << i);
        netPut32(b, km);
        netPut8(b, (unsigned)keysTaken);            // how many keys are already in the lock
        netPut8(b, (unsigned)state);                // 4 means the door was reached and the run is won
        netPut32(b, (unsigned)roomItems.size());
        unsigned char acc = 0; int bits = 0;
        for(auto& it : roomItems){
          unsigned v = (it.taken ? 1u : 0u) | (it.open ? 2u : 0u);
          acc |= (unsigned char)(v << bits); bits += 2;
          if(bits == 8){ netPut8(b, acc); acc = 0; bits = 0; }
        }
        if(bits > 0) netPut8(b, acc);
      }
      netLastHash = netHashBytes(1469598103934665603ull, b.data(), b.size());
      for(size_t i = 0; i < g_netSrv->conns.size(); i++) if(g_netSrv->conns[i].hs) g_netSrv->send((int)i, b.data(), b.size());
      netSnapsSent++;
      netTick++;
    }
  }
  // ---------- client: send my input, apply the host's snapshot
  if(netIsClient && g_netCli){
    if(g_netCli->open && !netHelloSent){
      std::vector<unsigned char> b;
      netPut8(b, NET_C_HELLO);
      netPut8(b, NET_PROTO);
      netPut8(b, (unsigned)netRoom.size());
      for(char ch : netRoom) netPut8(b, (unsigned char)ch);
      { std::string nm = netPlayerName.empty() ? std::string("PLAYER") : netPlayerName;
        if(nm.size() > 40) nm.resize(40);
        netPut8(b, (unsigned)nm.size());
        for(char ch : nm) netPut8(b, (unsigned char)ch); }
      g_netCli->send(b.data(), b.size());
      netHelloSent = true;
    }
    if(netClock >= netInputT){
      netInputT = netClock + 0.033;               // 30 Hz
      std::vector<unsigned char> b;
      unsigned fl = 0;
      if(aDown(A_FWD)) fl |= 1u;
      if(aDown(A_BACK)) fl |= 2u;
      if(aDown(A_LEFT)) fl |= 4u;
      if(aDown(A_RIGHT)) fl |= 8u;
      if(crouching) fl |= 16u;
      if(aDown(A_RUN)) fl |= 32u;
      netPut8(b, NET_C_INPUT);
      netPut8(b, (unsigned)(netTick & 255));
      netPut8(b, fl);
      netPutF(b, yaw);
      netPutF(b, pos.x); netPutF(b, pos.z);      // diagnostic: how far the client's guess drifted
      g_netCli->send(b.data(), b.size());
    }
    while(!g_netCli->inbox.empty()){
      std::vector<unsigned char> m = std::move(g_netCli->inbox.front());
      g_netCli->inbox.erase(g_netCli->inbox.begin());
      if(m.empty()) continue;
      NetReader r(m);
      unsigned type = r.u8();
      if(type == NET_H_WELCOME){
        r.u8();                                   // protocol
        netMyId = (int)r.u8();
        unsigned seed = r.u32();
        int diff = (int)r.u8();
        unsigned hn = r.bad ? 0u : r.u8();
        std::string hname;
        for(unsigned k = 0; k < hn && !r.bad; k++) hname.push_back((char)r.u8());
        if(!r.bad){ netHostName = hname; netBuildFromHost(seed, diff); netWelcomed = 1;
          fprintf(stderr, "net: welcome from host named '%s' as player %d\n", netHostName.c_str(), netMyId); }
      } else if(type == NET_H_GRANT){
        unsigned kd = r.u8();
        if(!r.bad && kd < IT_COUNT){
          for(int q = 0; q < 4; q++) if(inv[q] < 0){ inv[q] = (int)kd; break; }
          netGrants++;
        }
      } else if(type == NET_H_BYE){
        fprintf(stderr, "net: host refused the join (room code or version)\n");
        g_netCli->close();
      } else if(type == NET_H_SNAP){
        netLastHash = netHashBytes(1469598103934665603ull, m.data(), m.size());
        unsigned tick = r.u32();
        netTick = tick;
        unsigned np = r.u8();
        remotes.clear();
        for(unsigned k = 0; k < np; k++){
          unsigned id = r.u8();
          float x = r.f32(), z = r.f32(), yw = r.f32();
          unsigned char fl = (unsigned char)r.u8();
          if(r.bad) break;
          if((int)id == netMyId){
            pos.x = x; pos.z = z;                                     // my own body, from the host
            if((fl & 4u) && !netCaughtFlag){ netCaughtFlag = true; netCaught++; state = 5; endSel = 0; audio.lose(); }   // the host says caught
            continue;
          }
          if(netLastSeenX > -1e8f){
            float dx = x - netLastSeenX, dz = z - netLastSeenZ;
            netSeenRemoteTravelled += std::sqrt(dx * dx + dz * dz);
          }
          netLastSeenX = x; netLastSeenZ = z;
          RemotePlayer rp; rp.id = (int)id; rp.x = x; rp.z = z; rp.yaw = yw; rp.flags = fl;
          remotes.push_back(rp);
        }
        unsigned nm = r.u8();
        if(!r.bad && nm != monsters.size()) monsters.resize(nm);
        for(unsigned k = 0; k < nm && !r.bad; k++){
          Monster& mn = monsters[k];
          mn.kind = (int)r.u8();
          mn.x = r.f32(); mn.z = r.f32(); mn.yaw = r.f32();
          mn.state = (int)r.u8(); mn.animT = r.f32();
        }
        {
          unsigned ds = r.u8();
          if(!r.bad) doorOpen = (ds & 1u) != 0;
          unsigned km = r.u32();
          unsigned lk = r.u8();
          unsigned hs = r.u8();
          unsigned ni = r.u32();
          if(!r.bad){
            keysTaken = (int)lk;
            if(hs == 4 && state != 4){ state = 4; endSel = 0; audio.win(); netWins++; }   // one door, one win
            for(size_t i = 0; i < keys.size() && i < 32; i++) keys[i].taken = ((km >> i) & 1u) != 0;
            unsigned char acc = 0; int bits = 0;
            for(unsigned i = 0; i < ni; i++){
              if(bits == 0){ acc = (unsigned char)r.u8(); bits = 8; }
              if(r.bad) break;
              if(i < roomItems.size()){
                roomItems[i].taken = (acc & 1u) != 0;
                roomItems[i].open  = (acc & 2u) != 0;
              }
              acc = (unsigned char)(acc >> 2); bits -= 2;
            }
          }
        }
        netSnapsRecv++;
        netSyncRemoteViews(dt);
      }
    }
  }
}

void Game::updateGame(float dt){
  netStep(dt);
  const Diff& d = DIFFS[diffSel];
  {
    static float logT = 0.0f;
    logT += dt;
    CrashLog::setState("seed=%u diff=%d state=%d room=%d pos=%.1f,%.1f pack=%d,%d,%d,%d sel=%d search=%d t=%.2f hidden=%d enc=%d pieces=%d",
                       (unsigned)runSeed, diffSel, state, roomAt(pos.x, pos.z), pos.x, pos.z,
                       inv[0], inv[1], inv[2], inv[3], invSel, searchIdx, searchT, (int)hidden, (int)enc.active, (int)roomItems.size());
    if(logT > 5.0f){ logT = 0.0f; CrashLog::note("tick %s", CrashLog::state); }
  }
  propT += dt;
  doorAnim = doorOpen ? std::min(1.0f, doorAnim + dt * 1.1f) : std::max(0.0f, doorAnim - dt * 2.0f);
  // the key in flight: hand -> lock plate -> turned. The count only ticks when it lands.
  if(inserting && !insFreeze){
    insT += dt / insDur;
    if(insT >= 1.0f){
      inserting = false; insT = 0.0f;
      keysTaken++;
      plateFlash = 1.0f;
      landVel = -0.42f;                       // the little kick of the lock taking the key
      if(keysTaken >= keysNeeded){
        doorOpen = true; doorAnim = 0.0f; audio.door();
        toast("THE LAST KEY TURNS - THE DOOR OPENS");
      } else {
        char tb[64];
        snprintf(tb, sizeof tb, "KEY IN THE LOCK  %d/%d", keysTaken, keysNeeded);
        toast(tb);
      }
    }
  }
  plateFlash = std::max(0.0f, plateFlash - dt * 3.4f);
  grateAnim += ((hidden ? 1.0f : 0.0f) - grateAnim) * std::min(1.0f, dt * 7.0f);
  // keys are not picked up by walking over them: look at one and press the interact key
  // batteries are carried too, not swallowed on touch
  if(false)
  for(auto& b : batteries){
    if(b.taken) continue;
    float bdx = b.x - pos.x, bdz = b.z - pos.z;
    if(bdx * bdx + bdz * bdz < 1.2f * 1.2f){
      b.taken = true;
      battery = clampf(battery + 0.45f, 0.0f, 1.0f);
      audio.key();
      toast("BATTERY PICKED UP");
    }
  }
  // a hunter that reaches the vent you are hiding in starts the breathing encounter
  if(hidden && !enc.active){
    for(auto& mn : monsters){
      if(mn.blindT > 0.0f) continue;
      float hdx = mn.x - hideX, hdz = mn.z - hideZ;
      if(hdx * hdx + hdz * hdz < 2.2f * 2.2f){ startEncounter(); break; }
    }
  }
  if(enc.active) updateEncounter(dt);
  updateAtmosphere(dt);

  // monsters: chase when they can see the player, otherwise patrol toward a wandering target
  int pcx = (int)(pos.x / CELL), pcz = (int)(pos.z / CELL);
  {
    // how fast the player is actually moving, for the bat's crouch rule
    float mvd = std::sqrt((pos.x - prevPX) * (pos.x - prevPX) + (pos.z - prevPZ) * (pos.z - prevPZ));
    playerSpd = (dt > 0.0001f) ? mvd / dt : 0.0f;
    prevPX = pos.x; prevPZ = pos.z;
  }
  for(auto& mn : monsters){
    if(mn.blindT > 0.0f){
      // blinded by the ultra flash: it stands where it was, it cannot see or hear, and it cannot
      // catch you. This has to come before the sight test, or the hunter sees you on the very next
      // frame and goes straight back to the chase, which is exactly the bug being fixed.
      mn.blindT -= dt;
      if(mn.blindT < 0.0f) mn.blindT = 0.0f;
      mn.state = 3; mn.unseenT = 0.0f; mn.searchT = 0.0f; mn.pauseT = 0.0f; mn.listenT = 0.0f;
      mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1;
      mn.animT += dt * 0.10f;
      continue;
    }
    int mcx = (int)(mn.x / CELL), mcz = (int)(mn.z / CELL);
    float dx = pos.x - mn.x, dz = pos.z - mn.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    bool sees = !hidden && !g_calmShot && dist < d.vision * mn.visionMul && losClear(maze, mcx, mcz, pcx, pcz);
    // the bat hunts on movement: crouch and hold still and it looks straight through you
    if(sees && mn.kind == KIND_BAT && crouching && playerSpd < 0.6f) sees = false;
    if(sees){
      mn.state = 1; mn.unseenT = 0.0f; mn.pauseT = 0.0f;
      mn.lastSeenX = pos.x; mn.lastSeenZ = pos.z;
    } else if(mn.state == 1){
      // keep chasing the last known spot for a while before giving up
      mn.unseenT += dt;
      if(mn.unseenT > d.loseSight * mn.loseMul){
        // it has lost you: stop, listen, then search the flanks instead of following your trail
        mn.state = 2; mn.searchT = d.searchTime; mn.repathT = 0.0f;
        mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1;
        mn.searchPts = 0; mn.listenT = 0.9f;
        mn.searchAng = std::atan2(pos.x - mn.x, pos.z - mn.z);
      }
    }
    if(mn.state == 2){ mn.searchT -= dt; if(mn.searchT <= 0){ mn.state = 0; mn.listenT = 0.0f; mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1; } }

    if(dist < 1.15f && !hidden && !netIsClient){ state = 5; endSel = 0; audio.lose(); }
    // a remote body is caught the same way, and only the host gets to say so
    if(netIsHost){
      for(auto& rp : remotes){
        if(rp.caught) continue;
        float rdx = mn.x - rp.x, rdz = mn.z - rp.z;
        if(rdx * rdx + rdz * rdz < 1.15f * 1.15f){ rp.caught = true; netCaught++; }
      }
    }
    if(state != 1) return;                      // caught: stop simulating this frame

    mn.animT += dt;
    // ---- its own sound: footsteps only. The breathing is gone, from you and from it.
    // Steps are placed in the stereo field by bearing, so you hear which side it is on
    {
      float pdx = mn.x - pos.x, pdz = mn.z - pos.z;
      float pdist = std::sqrt(pdx * pdx + pdz * pdz);
      float pan = 0.0f;
      if(pdist > 0.001f){
        float rx = std::cos(yaw), rz = -std::sin(yaw);          // the camera's right vector
        pan = clampf((pdx * rx + pdz * rz) / pdist, -1.0f, 1.0f);
      }
      float occl = (sees || losClear(maze, mcx, mcz, pcx, pcz)) ? 0.0f : 1.0f;
      bool walking = (mn.listenT <= 0.0f) && (mn.state != 0 || mn.pauseT <= 0.0f) &&
                     (mn.pathI < (int)mn.path.size());
      if(pdist < 34.0f){
        if(walking){
          mn.stepT -= dt;
          if(mn.stepT <= 0.0f){
            audio.hunterStep(pdist, pan, occl);
            float spd = ((mn.state == 1) ? d.chase : d.patrol) * mn.speedMul;
            mn.stepT = clampf(1.05f / std::max(0.6f, spd), 0.14f, 1.4f);
          }
        }
        // no breathing: the hunter is heard by its steps and nothing else
      }
    }
    // a hunter that reached its patrol target stands and listens for a moment
    if(mn.state == 0 && mn.pauseT > 0.0f){ mn.pauseT -= dt; continue; }
    // searching: it stops dead, listens and sweeps its head before moving again
    if(mn.state == 2 && mn.listenT > 0.0f){
      mn.listenT -= dt;
      mn.yaw += dt * 1.25f;
      if(mn.listenT <= 0.0f) mn.repathT = 0.0f;
      continue;
    }
    mn.repathT -= dt;
    // while it can see you it heads for where you are; the moment it cannot, it only knows
    // where you were last seen and has to go and look there
    int gtx = sees ? pcx : (int)(mn.lastSeenX / CELL);
    int gtz = sees ? pcz : (int)(mn.lastSeenZ / CELL);
    bool exhausted = (mn.pathI >= (int)mn.path.size());
    if(mn.state == 2){
      if(exhausted){
        if(!mn.path.empty()){
          // reached the search point: listen here, then look somewhere else
          mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1;
          mn.searchPts++;
          mn.listenT = 1.1f + (frand()) * 1.1f;
          if(mn.searchPts >= 6) mn.searchT = 0.0f;      // six places, then it gives up
          continue;
        }
        // pick the next place: first where it lost you, then round the flanks - never
        // straight down the corridor you ran down
        int sx = -1, sz = -1;
        for(int attempt = 0; attempt < 24 && sx < 0; attempt++){
          if(mn.searchPts == 0){
            sx = (int)(mn.lastSeenX / CELL); sz = (int)(mn.lastSeenZ / CELL);
          } else {
            float side = (frand()) < 0.5f ? -1.0f : 1.0f;
            float off = side * (0.85f + (frand()) * 1.15f);
            float ang = mn.searchAng + off;
            float rad = (4.0f + (frand()) * 8.0f) / CELL;
            sx = (int)(mn.lastSeenX / CELL + std::cos(ang) * rad);
            sz = (int)(mn.lastSeenZ / CELL + std::sin(ang) * rad);
          }
          if(sx < 0 || sz < 0 || sx >= maze.W || sz >= maze.H){ sx = -1; continue; }
          if(maze.isWall(sx, sz)){ sx = -1; continue; }
        }
        bool got = (sx >= 0) && bfsPath(maze, mcx, mcz, sx, sz, mn.path);
        if(got){
          mn.pathI = mn.path.size() > 1 ? 1 : 0;
          mn.goalX = sx; mn.goalZ = sz;
        } else if(++mn.searchPts >= 6) mn.searchT = 0.0f;   // nowhere left to look
      }
    } else if(mn.state == 0){
      // patrol: one destination at a time; on arrival stand and listen, then pick another
      if(exhausted){
        if(!mn.path.empty()){
          mn.pauseT = d.pauseMin + (frand()) * (d.pauseMax - d.pauseMin);
          mn.path.clear();
          mn.pathI = 0;
          mn.goalX = mn.goalZ = -1;
        }
        if(mn.pauseT > 0.0f) continue;
        int pick = keys.empty() ? -1 : randi((int)keys.size());
        if(pick >= 0){ gtx = (int)(keys[pick].x / CELL); gtz = (int)(keys[pick].z / CELL); }
        else { gtx = maze.exitX; gtz = maze.exitZ; }
        if(bfsPath(maze, mcx, mcz, gtx, gtz, mn.path)){
          mn.pathI = mn.path.size() > 1 ? 1 : 0;   // skip the cell it is standing in
          mn.goalX = gtx; mn.goalZ = gtz;
        }
      }
    } else if(exhausted || mn.repathT <= 0.0f || gtx != mn.goalX || gtz != mn.goalZ){
      // chasing: straight at the player, repathed as he moves
      mn.repathT = 0.45f;
      if(bfsPath(maze, mcx, mcz, gtx, gtz, mn.path)){
        mn.pathI = mn.path.size() > 1 ? 1 : 0;
        mn.goalX = gtx; mn.goalZ = gtz;
      }
    }
    float sp = (mn.state == 1 ? d.chase : d.patrol) * mn.speedMul * dt;
    if(mn.pathI < (int)mn.path.size()){
      int cell = mn.path[mn.pathI];
      float tx = (cell % maze.W + 0.5f) * CELL, tz = (cell / maze.W + 0.5f) * CELL;
      float vx = tx - mn.x, vz = tz - mn.z;
      float len = std::sqrt(vx * vx + vz * vz);
      if(len < 0.15f) mn.pathI++;
      else {
        mn.x += vx / len * sp; mn.z += vz / len * sp;
        float want = std::atan2(vx, vz);
        float dy = want - mn.yaw;
        while(dy > 3.14159265f) dy -= 6.2831853f;
        while(dy < -3.14159265f) dy += 6.2831853f;
        mn.yaw += dy * clampf(dt * 7.0f, 0.0f, 1.0f);
      }
    }
  }

  // exit
  float ddx = doorX - pos.x, ddz = doorZ - pos.z;
  if(doorOpen && ddx * ddx + ddz * ddz < 2.2f * 2.2f){
    state = 4; endSel = 0; audio.win();
    newBest = st.recordTime(diffSel, timeSec);
    saveCfg();
  }

  // audio: hunter proximity drives the growl bed and the heartbeat
  float nearest = 1e9f;
  for(auto& mn : monsters){
    float mdx = pos.x - mn.x, mdz = pos.z - mn.z;
    nearest = std::fmin(nearest, std::sqrt(mdx * mdx + mdz * mdz));
  }
  float tension = (monsters.empty() || hidden) ? 0.0f : clampf(1.0f - nearest / 17.0f, 0.0f, 1.0f);
  audio.setTension(tension);
  audio.update(dt);
}

void Game::drawProps(const Mat4& vp, const Vec3& fwd){
  glUseProgram(propProg);
  glUniformMatrix4fv(glGetUniformLocation(propProg, "uVP"), 1, GL_FALSE, vp.m);
  glUniform3f(glGetUniformLocation(propProg, "uCam"), pos.x, pos.y, pos.z);
  glUniform3f(glGetUniformLocation(propProg, "uTorchPos"), pos.x, pos.y - 0.12f, pos.z);
  glUniform3f(glGetUniformLocation(propProg, "uTorchDir"), fwd.x, fwd.y, fwd.z);
  glUniform3f(glGetUniformLocation(propProg, "uMoonDir"), -0.35f, 0.42f, -0.84f);
  glUniform3f(glGetUniformLocation(propProg, "uFogColor"), 0.004f, 0.007f, 0.012f);
  glUniform1f(glGetUniformLocation(propProg, "uTorchOn"), torchOn ? 1.0f : 0.0f);
  glUniform1f(glGetUniformLocation(propProg, "uTorchRange"), 22.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFogNear"), 2.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFogFar"), st.fogFar);
  glUniform1f(glGetUniformLocation(propProg, "uAmbient"), 0.42f);
  glUniform1f(glGetUniformLocation(propProg, "uFlashAmt"), ultraFlashEnv());
  glUniform1f(glGetUniformLocation(propProg, "uBright"), st.brightness);
  glUniform1i(glGetUniformLocation(propProg, "uTex"), 0);
  glUniform3f(glGetUniformLocation(propProg, "uFillPos"), 0.0f, -1000.0f, 0.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFillGain"), 0.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFillRadius"), 2.6f);
  glUniform1f(glGetUniformLocation(propProg, "uCap"), 0.0f);
  glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  GLint uTintCol = glGetUniformLocation(propProg, "uTintCol");
  glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
  glBindTexture(GL_TEXTURE_2D, wallTex);
  glBindVertexArray(cubeVao);
  GLint uModel = glGetUniformLocation(propProg, "uModel");
  dbgKeyDrawn = dbgKeyCulled = 0; dbgKeyMask = dbgKeyCullMask = 0;
  // keys: the CC0 key model, turning slowly and floating just off the floor.
  // A cell being "in view" is not enough: the key has to be in an unbroken line from the eye,
  // otherwise it shows through the wall between you and it.
  for(int ki = 0; ki < (int)keys.size(); ki++){
    auto& k = keys[(size_t)ki];
    if(k.taken) continue;
    // line of sight is the only test: the old cell-visibility pass hid keys you could
    // actually see, and drew ones you could not
    if(!seesPoint(k.x, k.z, 30.0f)){ dbgKeyCulled++; if(ki < 32) dbgKeyCullMask |= (1u << ki); continue; }
    dbgKeyDrawn++; if(ki < 32) dbgKeyMask |= (1u << ki);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 2.6f);
    glUniform3f(uTintCol, 1.0f, 0.95f, 0.15f);      // keys are yellow
    if(mKey.ok){
      float bob = std::sin(propT * 2.0f + k.x * 0.7f + k.z * 1.3f) * 0.045f;
      float sc = 0.30f / mKey.height;
      Mat4 m = modelForRot(k.x, 0.34f + bob, k.z, sc, propT * 1.2f + k.z);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(mKey.vao);
      glDrawArrays(GL_TRIANGLES, 0, mKey.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelFor(k.x, 0.55f, k.z, 0.26f, 0.26f, 0.26f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // dust motes in the torch beam
  for(auto& m : motes){
    int mx = (int)(m.x / CELL), mz = (int)(m.z / CELL);
    if(mx < 0 || mz < 0 || mx >= maze.W || mz >= maze.H) continue;
    if(!visible[maze.idx(mx, mz)]) continue;
    Mat4 m4 = modelFor(m.x, m.y, m.z, 0.022f, 0.022f, 0.022f);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, m4.m);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.7f);
    glUniform3f(uTintCol, 0.90f, 0.90f, 0.86f);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // blob shadows under the hunters, so they read against the floor
  {
    glBindTexture(GL_TEXTURE_2D, shadowTex);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for(auto& mn : monsters){
      int mx = (int)(mn.x / CELL), mz = (int)(mn.z / CELL);
      if(mx < 0 || mz < 0 || mx >= maze.W || mz >= maze.H) continue;
      if(!visible[maze.idx(mx, mz)]) continue;
      Mat4 m = modelFor(mn.x, 0.02f, mn.z, 1.25f, 0.005f, 1.25f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.0f);
      glUniform3f(uTintCol, 0.0f, 0.0f, 0.0f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    }
    glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, wallTex);
  }
  // the other player: the same rigged model the hunters use, driven by the host's snapshots, with the
  // lamp he carries so a friend stays findable in the dark
  for(auto& rp : remotes){
    if(!seesPoint(rp.x, rp.z, 34.0f)) continue;
    const RemoteView* v = nullptr;
    for(auto& q : remoteViews) if(q.id == rp.id) v = &q;
    float at = v ? v->animT : 0.0f;
    bool walking = v && v->moving;
    // the wire carries his camera yaw, whose forward is (-sin,-cos); the model is built facing +Z, so
    // drawn straight it walks backwards. Half a turn puts his face where he is going.
    float rpYaw = rp.yaw + 3.14159265f;
#ifdef MAZE_NO_TEST_HOOKS
#else
    if(g_remoteYawLegacy) rpYaw = rp.yaw;      // photo hook: the old, wrong facing, for the before shot
#endif
    if(g_walkPhase >= 0.0f && !g_remoteAway){ walking = true; at = g_walkPhase; rp.yaw = yaw + 1.5707963f; }   // photo: a held stride, seen from the side
    if(g_remoteAway){ walking = true; at = 0.42f; }                                    // photo: mid-stride, walking away
    glBindTexture(GL_TEXTURE_2D, shadowTex);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    {
      Mat4 sh = modelFor(rp.x, 0.02f, rp.z, 0.95f, 0.005f, 0.95f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, sh.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.0f);
      glUniform3f(uTintCol, 0.0f, 0.0f, 0.0f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, wallTex);
    if(skelFriend.ok){
      // clip slot 0 is idle, 1 is a walk: walking when the host's snapshots moved him, idle when not
      int ai = walking ? 1 : 0;
      float rate = walking ? 1.15f : 1.0f;
      skelSkin(skelFriend, ai, at * rate);
      float target = 1.78f;                       // a person, a head shorter than a hunter
      float sc = target / skelFriend.height;
      float baseY = -skelFriend.minY * sc;
      Mat4 m = modelForRot(rp.x, baseY, rp.z, sc, rpYaw);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindTexture(GL_TEXTURE_2D, whiteTex);     // no texture of its own: the model carries its own colours
      glUniform1f(glGetUniformLocation(propProg, "uVC"), 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.00f);
      glUniform3f(glGetUniformLocation(propProg, "uFillPos"), rp.x, 1.15f, rp.z);   // his own small fill
      glUniform1f(glGetUniformLocation(propProg, "uFillGain"), 2.2f);
      glUniform1f(glGetUniformLocation(propProg, "uCap"), 1.0f);   // he is lit and shaded, never clipped
      glUniform3f(uTintCol, 1.00f, 1.00f, 1.00f); // the lamp is warm; the man is himself
      glBindVertexArray(skelFriend.vao);
      glDrawElements(GL_TRIANGLES, skelFriend.indexCount, skelFriend.idx16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, (void*)0);
      glBindVertexArray(cubeVao);
      glUniform1f(glGetUniformLocation(propProg, "uVC"), 0.0f);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uFillGain"), 0.0f);
      glUniform1f(glGetUniformLocation(propProg, "uCap"), 0.0f);
    } else if(skelHunter.ok){
      int ai = walking ? 1 : 0;
      float rate = walking ? 1.05f : 1.0f;
      skelSkin(skelHunter, ai, at * rate);
      float target = 1.86f;
      float sc = target / skelHunter.height;
      float baseY = -skelHunter.minY * sc;
      Mat4 m = modelForRot(rp.x, baseY, rp.z, sc, rp.yaw);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindTexture(GL_TEXTURE_2D, hunterTex);
      glUniform1f(glGetUniformLocation(propProg, "uVC"), 0.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      glUniform3f(uTintCol, 1.00f, 0.84f, 0.58f);
      glBindVertexArray(skelHunter.vao);
      glDrawElements(GL_TRIANGLES, skelHunter.indexCount, skelHunter.idx16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, (void*)0);
      glBindVertexArray(cubeVao);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    } else {
      // no rig on this machine: the old boxes, so a friend is still visible rather than invisible
      Mat4 base = matT(rp.x, 0.0f, rp.z) * matRy(rpYaw);
      static const float body[4][6] = {
        { -0.11f, 0.42f, 0.00f, 0.16f, 0.84f, 0.22f },
        {  0.11f, 0.42f, 0.00f, 0.16f, 0.84f, 0.22f },
        {  0.00f, 1.06f, 0.00f, 0.52f, 0.64f, 0.30f },
        {  0.00f, 1.54f, 0.00f, 0.30f, 0.30f, 0.30f },
      };
      for(auto& q : body){
        Mat4 m = base * modelFor(q[0], q[1], q[2], q[3], q[4], q[5]);
        glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
        glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.90f);
        glUniform3f(uTintCol, 1.00f, 0.78f, 0.46f);
        glDrawArrays(GL_TRIANGLES, 0, 36);
      }
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    }
    // the lamp in his hand: a small warm cube, the thing that makes a friend findable
    {
      Mat4 lamp = matT(rp.x, 1.24f, rp.z) * matRy(rpYaw) * modelFor(0.20f, 0.0f, 0.16f, 0.10f, 0.14f, 0.10f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, lamp.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 4.20f);
      glUniform3f(uTintCol, 1.00f, 0.82f, 0.52f);
      glUniform1f(glGetUniformLocation(propProg, "uCap"), 1.0f);   // the lamp is his too: warm, never a white block
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glUniform1f(glGetUniformLocation(propProg, "uCap"), 0.0f);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    }
  }
  // notes: a printed sheet lying on the floor, each at its own angle
  for(auto& n : notes){
    int nx = (int)(n.x / CELL), nz = (int)(n.z / CELL);
    if(nx < 0 || nz < 0 || nx >= maze.W || nz >= maze.H) continue;
    if(!visible[maze.idx(nx, nz)]) continue;
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.9f);
    glUniform3f(uTintCol, 0.82f, 0.78f, 0.66f);
    if(mNote.ok){
      float sc = 0.46f / 0.301f;             // the sheet's long side is 0.301 in model units
      Mat4 m = matT(n.x, 0.012f, n.z) * matRy(n.x * 0.37f + n.z * 0.11f) * matS(sc);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(mNote.vao);
      glDrawArrays(GL_TRIANGLES, 0, mNote.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelFor(n.x, 0.02f, n.z, 0.34f, 0.012f, 0.46f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // battery pickups
  for(auto& b : batteries){
    if(b.taken) continue;
    int bx = (int)(b.x / CELL), bz = (int)(b.z / CELL);
    if(bx < 0 || bz < 0 || bx >= maze.W || bz >= maze.H) continue;
    if(!visible[maze.idx(bx, bz)]) continue;
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.5f);
    glUniform3f(uTintCol, 0.55f, 0.85f, 0.45f);
    if(mBattery.ok){
      // the cell model is authored lying down, so it gets stood up and turned slowly on the spot
      if(!seesPoint(b.x, b.z, 26.0f)) continue;
      float bob = std::sin(propT * 1.7f + b.x) * 0.02f;
      float sc = 0.30f / 0.068f;
      Mat4 m = matT(b.x, 0.04f + bob, b.z) * matRy(propT * 0.9f + b.z) * matRx(-1.5707964f) * matS(sc);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(mBattery.vao);
      glDrawArrays(GL_TRIANGLES, 0, mBattery.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelFor(b.x, 0.30f, b.z, 0.16f, 0.30f, 0.16f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // thrown cans
  for(auto& c : cans){
    int ccx = (int)(c.x / CELL), ccz = (int)(c.z / CELL);
    if(ccx < 0 || ccz < 0 || ccx >= maze.W || ccz >= maze.H) continue;
    if(!visible[maze.idx(ccx, ccz)]) continue;
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.25f);
    glUniform3f(uTintCol, 0.78f, 0.78f, 0.72f);
    if(mCan.ok){
      float sc = 0.13f / mCan.height;
      Mat4 m = matT(c.x, c.y - mCan.minY * sc, c.z) * matRy(c.spin) * matRx(c.spin * 0.6f) * matS(sc);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(mCan.vao);
      glDrawArrays(GL_TRIANGLES, 0, mCan.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelForRot(c.x, c.y, c.z, 0.14f, c.spin);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // exit door
  {
    bool vis = visible[maze.idx(maze.exitX, maze.exitZ)];
    if(vis){
      glBindTexture(GL_TEXTURE_2D, metalTex);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), doorOpen ? 0.85f : 1.05f);
      glUniform3f(uTintCol, doorOpen ? 0.30f : 0.45f, doorOpen ? 1.0f : 1.0f, doorOpen ? 0.35f : 0.40f);   // the exit is green
      {
        // a built frame fills the cell face: two posts and a header, and the opening between
        // them is exactly what the leaf has to seal when it is shut
        const float OPEN_W = 2.32f, OPEN_H = 2.30f, LEAF_T = 0.16f;
        Mat4 base = matT(doorX, 0.0f, doorZ) * matRy(doorYaw);
        auto box = [&](float lx, float ly, float lz, float sx, float sy, float sz){
          Mat4 mm = base * matT(lx, ly, lz) * modelFor(0, 0, 0, sx, sy, sz);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, mm.m);
          glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        box(-1.31f, WALL_H * 0.5f, 0.0f, 0.30f, WALL_H, 0.36f);
        box( 1.31f, WALL_H * 0.5f, 0.0f, 0.30f, WALL_H, 0.36f);
        box( 0.0f, (OPEN_H + WALL_H) * 0.5f, 0.0f, 2.62f, WALL_H - OPEN_H, 0.36f);
        // the leaf hangs on the left post and swings 100 degrees back against the corridor wall
        float ang = doorAnim * 1.75f;
        Mat4 leafBase = base * matT(-OPEN_W * 0.5f, 0.0f, 0.0f) * matRy(-ang);
        auto leafBox = [&](float u, float y, float z, float sx, float sy, float sz){
          Mat4 mm = leafBase * matT(u, y, z) * modelFor(0, 0, 0, sx, sy, sz);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, mm.m);
          glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        leafBox(OPEN_W * 0.5f, OPEN_H * 0.5f, 0.0f, OPEN_W, OPEN_H, LEAF_T);   // the slab, fills the opening
        leafBox(OPEN_W * 0.5f, 1.60f, 0.0f, OPEN_W - 0.30f, 0.06f, LEAF_T + 0.03f);  // a rib across it
        leafBox(OPEN_W - 0.28f, 1.25f, LEAF_T * 0.5f + 0.03f, 0.26f, 0.34f, 0.06f); // the lock plate
        // every key you have turned in is still hanging in the lock
        if(mKey.ok){
          int kn = std::min(keysTaken, 12);
          for(int i = 0; i < kn; i++){
            float a = (float)i * 0.47f;
            float rr = 0.05f + 0.016f * (float)i;
            Mat4 kk = leafBase * matT(OPEN_W - 0.28f + std::cos(a) * rr, 1.25f + std::sin(a) * rr, LEAF_T * 0.5f + 0.08f + 0.010f * (float)(i / 4))
                    * matRy(a * 1.7f) * matRx(1.25f) * matS(0.10f / mKey.height);
            glUniformMatrix4fv(uModel, 1, GL_FALSE, kk.m);
            glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.7f);
            glUniform3f(uTintCol, 0.95f, 0.80f, 0.40f);
            glBindVertexArray(mKey.vao);
            glDrawArrays(GL_TRIANGLES, 0, mKey.count);
            glBindVertexArray(cubeVao);
          }
          glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
          glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
        }
        // the plate glows with every key that goes in
        if(plateFlash > 0.001f){
          Mat4 pm = leafBase * matT(OPEN_W - 0.28f, 1.25f, LEAF_T * 0.5f + 0.05f) * modelFor(0, 0, 0, 0.34f, 0.42f, 0.02f);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, pm.m);
          glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f + plateFlash * 2.2f);
          glUniform3f(uTintCol, 0.62f, 0.86f, 0.70f);
          glDrawArrays(GL_TRIANGLES, 0, 36);
        }
      }
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      glBindTexture(GL_TEXTURE_2D, wallTex);
    }
  }
  // the key in flight: from the right hand up to the plate, spinning, then it is gone
  if(inserting && mKey.ok){
    Mat4 lm = matT(doorX, 0.0f, doorZ) * matRy(doorYaw) * matT(-1.16f, 0.0f, 0.0f) * matRy(-doorAnim * 1.75f)
             * matT(2.32f - 0.28f, 1.25f, 0.08f + 0.16f * 0.5f);
    Vec3 lockW(lm.m[12], lm.m[13], lm.m[14]);
    // the same eye the view uses, rebuilt here because drawProps only gets the forward vector
    Vec3 r2(std::cos(yaw), 0, -std::sin(yaw));
    Vec3 u2 = cross(r2, fwd);
    Vec3 eye2 = pos + r2 * (lean * (hidden ? 0.34f : 0.62f) * peekRoom() + (hidden ? 0.0f : bobX));
    eye2.y += hidden ? 0.0f : (bobY + landDip);
    Vec3 toEye = eye2 - lockW;
    float len = std::sqrt(toEye.x * toEye.x + toEye.y * toEye.y + toEye.z * toEye.z);
    if(len > 1e-4f) lockW = lockW + toEye * (0.10f / len);        // sit just off the plate face
    Vec3 handW = eye2 + fwd * 0.52f + r2 * 0.30f - u2 * 0.32f;
    float t = clampf(insT, 0.0f, 1.0f);
    float e = t * t * (3.0f - 2.0f * t);                            // ease in and out
    Vec3 ctrl = (handW + lockW) * 0.5f + r2 * 0.26f - u2 * 0.10f;
    Vec3 P = handW * ((1.0f - e) * (1.0f - e)) + ctrl * (2.0f * (1.0f - e) * e) + lockW * (e * e);
    float sc = (0.16f - 0.05f * e) / mKey.height;
    float spin = t * 13.0f;
    Mat4 km = matT(P.x, P.y - mKey.minY * sc, P.z) * matRy(spin) * matRx(spin * 0.30f) * matS(sc);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, km.m);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.9f);
    glUniform3f(uTintCol, 0.98f, 0.85f, 0.46f);
    glBindVertexArray(mKey.vao);
    glDrawArrays(GL_TRIANGLES, 0, mKey.count);
    glBindVertexArray(cubeVao);
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // the things lying about in the big rooms: one small lit block each, coloured by what it is
  glDisable(GL_CULL_FACE);          // the unit cube is wound inwards
  glUniform1f(glGetUniformLocation(propProg, "uVC"), 0.0f);
  {
    // the four kinds of furniture, built from boxes: a filing cabinet, a desk, a bookshelf and a
    // wardrobe. Each one holds one item and each one opens when it is searched, so open always
    // means searched. The open part is a drawer or a door slid out of its own footprint, and it
    // is never a collider, so it cannot block him and cannot reach through a wall.
    auto part = [&](const RoomItem& it, float along, float y, float across, float depth, float hgt, float wid,
                    float cr, float cg, float cb){
      float px = it.x + it.fx * along - it.fz * across;
      float pz = it.z + it.fz * along + it.fx * across;
      float sx = std::fabs(it.fx) * depth + std::fabs(it.fz) * wid;
      float sz = std::fabs(it.fz) * depth + std::fabs(it.fx) * wid;
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.25f);
      glUniform3f(uTintCol, cr, cg, cb);
      Mat4 m = modelFor(px, y, pz, sx, hgt, sz);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(cubeVao);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    };
    for(auto& it : roomItems){
      int bx = (int)(it.x / CELL), bz = (int)(it.z / CELL);
      if(bx < 0 || bz < 0 || bx >= maze.W || bz >= maze.H) continue;
      if(!visible[maze.idx(bx, bz)]) continue;
      if(!seesPoint(it.x, it.z, 24.0f)) continue;
      float o = it.openT;
      if(it.type == 0){
        part(it, 0.0f, 0.62f, 0.0f, 0.46f, 1.24f, 0.56f, 0.40f, 0.43f, 0.47f);
        part(it, 0.20f * o, 0.86f, 0.0f, 0.06f, 0.26f, 0.50f, 0.52f, 0.56f, 0.60f);
        part(it, 0.20f * o, 0.44f, 0.0f, 0.06f, 0.26f, 0.50f, 0.46f, 0.50f, 0.54f);
      } else if(it.type == 1){
        part(it, 0.0f, 0.74f, 0.0f, 0.62f, 0.07f, 1.15f, 0.42f, 0.31f, 0.22f);
        for(int sx2 = -1; sx2 <= 1; sx2 += 2)
          for(int sz2 = -1; sz2 <= 1; sz2 += 2)
            part(it, 0.0f, 0.35f, (float)sx2 * 0.51f, (float)sz2 * 0.24f, 0.70f, 0.07f, 0.34f, 0.25f, 0.17f);
        part(it, 0.20f * o, 0.56f, 0.0f, 0.42f, 0.18f, 0.52f, 0.38f, 0.28f, 0.20f);
      } else if(it.type == 2){
        part(it, 0.0f, 0.90f, 0.0f, 0.30f, 1.80f, 0.95f, 0.34f, 0.25f, 0.18f);
        for(int i2 = 0; i2 < 3; i2++) part(it, 0.02f, 0.42f + (float)i2 * 0.52f, 0.0f, 0.34f, 0.04f, 0.88f, 0.44f, 0.33f, 0.23f);
        part(it, 0.22f * o, 0.28f, 0.0f, 0.34f, 0.24f, 0.60f, 0.46f, 0.34f, 0.22f);
      } else if(it.type == 3){
        part(it, 0.0f, 0.95f, 0.0f, 0.52f, 1.90f, 0.98f, 0.30f, 0.23f, 0.17f);
        part(it, 0.27f, 0.95f, -0.46f * o, 0.05f, 1.74f, 0.47f, 0.38f, 0.29f, 0.21f);
        part(it, 0.27f, 0.95f,  0.46f * o, 0.05f, 1.74f, 0.47f, 0.36f, 0.27f, 0.20f);
      } else {
        // the bed: a headboard against the wall, four legs, a low base, a mattress and a pillow.
        // The base is at 0.34 m, so there is a real gap underneath it, and the camera goes down
        // there when he is under it.
        part(it, -0.94f, 0.62f, 0.0f, 0.10f, 1.24f, 1.42f, 0.26f, 0.20f, 0.15f);
        for(int sx2 = -1; sx2 <= 1; sx2 += 2)
          for(int sz2 = -1; sz2 <= 1; sz2 += 2)
            part(it, (float)sx2 * 0.84f, 0.17f, (float)sz2 * 0.60f, 0.10f, 0.34f, 0.10f, 0.24f, 0.18f, 0.13f);
        part(it, 0.0f, 0.40f, 0.0f, 2.00f, 0.12f, 1.40f, 0.30f, 0.23f, 0.17f);
        part(it, 0.02f, 0.57f, 0.0f, 1.92f, 0.22f, 1.32f, 0.50f, 0.48f, 0.46f);
        part(it, -0.62f, 0.73f, 0.0f, 0.44f, 0.14f, 0.92f, 0.70f, 0.68f, 0.64f);
        part(it, 0.45f, 0.71f, 0.0f, 0.92f, 0.09f, 1.30f, 0.34f, 0.28f, 0.26f);
      }
      if(!it.taken && it.kind >= 0 && it.openT > 0.55f){
        static const float ic[IT_COUNT][3] = {
          { 0.45f, 0.95f, 0.50f }, { 0.95f, 0.70f, 0.30f }, { 0.75f, 0.45f, 1.00f },
          { 0.40f, 0.90f, 0.95f }, { 0.95f, 0.55f, 0.20f },
        };
        int kk = it.kind < 0 ? 0 : (it.kind >= IT_COUNT ? 0 : it.kind);
        // every item is its own object now: the battery and the energy can from their model files,
        // the bottle, the ultra flash and the egg timer from the lathe meshes
        const std::vector<ItemPart>* parts = &mBatteryP;
        ObjMesh* pick = nullptr;
        if(kk == IT_BOTTLE) pick = &mBottle;
        else if(kk == IT_ENERGY) pick = &mCan;
        else if(kk == IT_FLASH) parts = &mFlashP;
        else if(kk == IT_TIMER) parts = &mTimerP;
        float px = it.x + it.fx * 0.22f, pz = it.z + it.fz * 0.22f;
        glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.35f);
        glUniform3f(uTintCol, ic[kk][0], ic[kk][1], ic[kk][2]);
        if(getenv("MAZE_ITEM_DEBUG")) fprintf(stderr, "item draw: kind %d mesh %s tris %d at %.2f,%.2f\n",
                                             kk, pick->ok ? "model" : "cube", pick->ok ? pick->count / 3 : 36, px, pz);
        if(pick && pick->ok){
          float sc = 0.30f / pick->height;
          Mat4 m = matT(px, 0.30f - pick->minY * sc, pz) * matRy(it.x * 1.7f + it.z) * matS(sc);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
          glBindVertexArray(pick->vao);
          glDrawArrays(GL_TRIANGLES, 0, pick->count);
        } else if(!parts->empty()){
          Mat4 base = matT(px, 0.30f, pz) * matRy(it.x * 1.7f + it.z);
          drawItemParts(*parts, base, 0.30f, ic[kk]);
        } else {
          Mat4 m = modelFor(px, 0.42f, pz, 0.16f, 0.16f, 0.16f);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
          glBindVertexArray(cubeVao);
          glDrawArrays(GL_TRIANGLES, 0, 36);
        }
      }
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    }
  }
  if(g_itemCard >= 0 && g_itemCard < IT_COUNT){
    // capture only (--item-card N): the item on its own, 1.2 m in front of the lens at eye height,
    // lit by the torch, so the model can be judged without a piece of furniture in the way
    ObjMesh* pick = nullptr;
    const std::vector<ItemPart>* parts = &mBatteryP;
    if(g_itemCard == IT_BOTTLE) pick = &mBottle;
    else if(g_itemCard == IT_ENERGY) pick = &mCan;
    else if(g_itemCard == IT_FLASH) parts = &mFlashP;
    else if(g_itemCard == IT_TIMER) parts = &mTimerP;
    static const float card[IT_COUNT][3] = {
      { 0.55f, 0.95f, 0.60f }, { 0.95f, 0.72f, 0.35f }, { 0.80f, 0.55f, 1.00f },
      { 0.45f, 0.90f, 0.95f }, { 0.98f, 0.60f, 0.25f },
    };
    Vec3 c = lastEye + lastFwd * 0.66f;
    if(pick && pick->ok){
      float sc = 0.34f / pick->height;
      Mat4 m = matT(c.x, c.y - pick->height * sc * 0.5f, c.z) * matRy(0.7f) * matS(sc);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.25f);
      glUniform3f(uTintCol, card[g_itemCard][0], card[g_itemCard][1], card[g_itemCard][2]);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(pick->vao);
      glDrawArrays(GL_TRIANGLES, 0, pick->count);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      fprintf(stderr, "item-card: kind %d tris %d at %.2f,%.2f,%.2f\n", g_itemCard, pick->count / 3, c.x, c.y, c.z);
    } else if(!parts->empty()){
      Mat4 base = matT(c.x, c.y - 0.26f, c.z) * matRy(0.7f);
      drawItemParts(*parts, base, 0.34f, card[g_itemCard], 1.55f);
      int tris = 0; for(auto& q : *parts) tris += q.m.count / 3;
      fprintf(stderr, "item-card: kind %d %d parts %d tris at %.2f,%.2f,%.2f\n", g_itemCard, (int)parts->size(), tris, c.x, c.y, c.z);
    }
  }
  glDisable(GL_CULL_FACE);          // and it stays off for everything drawn after the cubes
  // monsters
  for(auto& mn : monsters){
    bool vis = visible[maze.idx((int)(mn.x / CELL), (int)(mn.z / CELL))];
    if(!vis) continue;
    int mi = mn.kind;                                      // its own model: skeleton, bat or slime
    ObjMesh& om = monMesh[mi];
    static const float monTint[3][3] = {
      { 0.95f, 0.92f, 0.85f },   // skeleton
      { 0.55f, 0.46f, 0.66f },   // bat
      { 0.58f, 0.90f, 0.55f },   // slime
    };
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    glUniform3f(uTintCol, monTint[mi][0], monTint[mi][1], monTint[mi][2]);
    SkelModel* sk = (mi == 0) ? &skelHunter : (mi == 1 ? &skelBat : &skelSlime);
    if(sk->ok){
      // a real rigged monster: clip slot 0 idle, 1 walk, 2 run, all driven by the hunter's state
      int ai = (mn.state == 3) ? 0 : ((mn.state == 1) ? 2 : (mn.pauseT > 0.0f ? 0 : 1));
      float rate = (mn.state == 1) ? 1.15f : 1.0f;
      skelSkin(*sk, ai, mn.animT * rate);
      float target = (mi == 1) ? 1.35f : (mi == 2 ? 1.20f : 1.95f);
      float s = target / sk->height;
      float baseY = -sk->minY * s;
      if(mi == 1) baseY += 1.05f + std::sin(mn.animT * 3.0f) * 0.12f;   // the bat hovers
      Mat4 m = modelForRot(mn.x, baseY, mn.z, s, mn.yaw);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindTexture(GL_TEXTURE_2D, mi == 0 ? hunterTex : whiteTex);
      glUniform1f(glGetUniformLocation(propProg, "uVC"), mi == 0 ? 0.0f : 1.0f);
      glBindVertexArray(sk->vao);
      glDrawElements(GL_TRIANGLES, sk->indexCount, sk->idx16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, (void*)0);
      glBindVertexArray(cubeVao);
      glUniform1f(glGetUniformLocation(propProg, "uVC"), 0.0f);
      glBindTexture(GL_TEXTURE_2D, wallTex);
    } else if(om.ok){
      float s = 1.95f / om.height;
      float bob = std::sin(mn.animT * 7.0f) * 0.06f;
      Mat4 m = modelForRot(mn.x, -om.minY * s + bob, mn.z, s, mn.yaw + 3.14159265f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(om.vao);
      glDrawArrays(GL_TRIANGLES, 0, om.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelFor(mn.x, 0.95f, mn.z, 0.62f, 1.9f, 0.42f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.30f);
      glUniform3f(uTintCol, 0.75f, 0.22f, 0.22f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // vents: a metal grate, which lifts and tilts while you are down inside it
  for(auto& v : vents){
    bool vis = visible[maze.idx((int)(v.x / CELL), (int)(v.z / CELL))];
    if(!vis) continue;
    glBindTexture(GL_TEXTURE_2D, metalTex);
    float mine = 0.0f;
    if(grateAnim > 0.01f){
      float ddx = v.x - pos.x, ddz = v.z - pos.z;
      if(ddx * ddx + ddz * ddz < 1.3f) mine = grateAnim;
    }
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.34f);
    if(mGrate.ok){
      float sc = 1.7f / 2.0f;
      Mat4 m = matT(v.x, 0.02f + mine * 0.26f, v.z) * matRy(0.0f) * matRx(-mine * 1.15f) * matS(sc);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glBindVertexArray(mGrate.vao);
      glDrawArrays(GL_TRIANGLES, 0, mGrate.count);
      glBindVertexArray(cubeVao);
    } else {
      Mat4 m = modelFor(v.x, 0.055f, v.z, 1.7f, 0.11f, 1.7f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glDrawArrays(GL_TRIANGLES, 0, 36);
    }
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  glBindTexture(GL_TEXTURE_2D, wallTex);
  // key beacons: additive pillars over the maze so keys read from a distance
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glDepthMask(GL_FALSE);
  glDisable(GL_DEPTH_TEST);
  for(auto& k : keys){
    if(k.taken) continue;
    float ddx = k.x - pos.x, ddz = k.z - pos.z;
    float dd = std::sqrt(ddx * ddx + ddz * ddz);
    if(dd > 46.0f || dd < 4.5f) continue;
    float a = clampf((dd - 4.5f) / 26.0f, 0.0f, 1.0f);
    Mat4 m = modelFor(k.x, 3.0f, k.z, 0.13f, 5.6f, 0.13f);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.10f + 0.30f * a);
    glDrawArrays(GL_TRIANGLES, 0, 36);
  }
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  glBindVertexArray(0);
}

void Game::ensureSceneTarget(int w, int h){
  if(w == sceneW && h == sceneH && sceneFbo) return;
  sceneW = w; sceneH = h;
  if(!sceneFbo){ glGenFramebuffers(1, &sceneFbo); glGenTextures(1, &sceneCol); glGenRenderbuffers(1, &sceneDepth); }
  glBindTexture(GL_TEXTURE_2D, sceneCol);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindRenderbuffer(GL_RENDERBUFFER, sceneDepth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneCol, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sceneDepth);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::ensurePostTarget(int w, int h){
  // the effect pass runs at the scene resolution, not the window's, so render scale still buys
  // speed on a weak GPU. One extra blit is cheaper than a full-resolution pass.
  if(w == postW && h == postH && postFbo) return;
  postW = w; postH = h;
  if(!postFbo){ glGenFramebuffers(1, &postFbo); glGenTextures(1, &postCol); }
  glBindTexture(GL_TEXTURE_2D, postCol);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, postFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, postCol, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::ensureDevTarget(int w, int h){
  if(w == devW && h == devH && devFbo) return;
  devW = w; devH = h;
  if(!devFbo){ glGenFramebuffers(1, &devFbo); glGenTextures(1, &devCol); }
  glBindTexture(GL_TEXTURE_2D, devCol);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, devFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, devCol, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::drawDevice3D(){
  // The handheld is held, not dropped into the world: it is laid out in view space, anchored to
  // the lower right of the frame, so nothing in the world can clip or occlude it and no DEVICE
  // SIZE setting can push any of it off screen. It still carries the head bob and a short swing
  // and tilt, and TAB slides it up from under the bottom edge and back down again.
  float bx = bobX * 0.55f, by = (bobY + landDip) * 0.45f;
  float s = clampf(st.devScale, 0.70f, 1.60f);
  const float canvasAspect = 512.0f / 436.0f;
  const float d = 0.42f;                     // how far the panel sits from the eye
  float tanHalf = std::tan(0.5f * effFov * 3.14159265f / 180.0f);
  float aspect = (float)p->width / (float)std::max(1, p->height);
  // how much of the frame it covers, as a fraction of the frame: it grows with DEVICE SIZE, but
  // never past the margins, so the whole panel and its footer stay inside the picture
  float hf = std::min(0.52f * s, 0.66f);   // a glance in the corner, not half the frame
  float wf = hf * canvasAspect / aspect;
  if(wf > 0.44f){ wf = 0.44f; hf = wf * aspect / canvasAspect; }
  float rightNdc = 0.90f, bottomNdc = -0.93f;
  // the slide: parked under the bottom edge at 0, up in his hand at 1
  float e = devAnim * devAnim * (3.0f - 2.0f * devAnim);
  bottomNdc -= (1.0f - e) * (2.0f * hf + 0.10f);
  float a = -0.20f;                          // swing the screen towards the middle
  float tilt = 0.13f;                        // and tip the top back a touch
  float ca = std::cos(a), sa = std::sin(a), ct = std::cos(tilt), stl = std::sin(tilt);
  // the swing and the tip put the corners at different depths, so the panel projects a little
  // bigger than its flat box. Fit it to the box, then plant its lower right corner in the corner.
  // The panel is swung and tipped, so its corners sit at four different depths and the projection
  // makes it bigger than its flat size. Lay the quad out around the eye axis, measure where its
  // corners actually land in the frame, then fit that box into the target box and plant it in the
  // lower right corner. Back-projecting each corner at its own depth keeps the tilt exact.
  float hw = wf * d * tanHalf * aspect, hh = hf * d * tanHalf;
  float nx[4], ny[4], zz[4];
  float mnx = 1e9f, mxx = -1e9f, mny = 1e9f, mxy = -1e9f;
  for(int i = 0; i < 4; i++){
    float u = (i & 1) ? hw : -hw, vv = (i & 2) ? hh : -hh;
    float x = u * ca, y = vv * ct, z = d + u * sa + vv * stl;
    if(z < 0.10f) z = 0.10f;
    zz[i] = z;
    nx[i] = x / (z * tanHalf * aspect);
    ny[i] = y / (z * tanHalf);
    mnx = std::min(mnx, nx[i]); mxx = std::max(mxx, nx[i]);
    mny = std::min(mny, ny[i]); mxy = std::max(mxy, ny[i]);
  }
  float k = std::min(2.0f * wf / std::max(1e-4f, mxx - mnx), 2.0f * hf / std::max(1e-4f, mxy - mny));
  float X0 = rightNdc - (mxx - mnx) * k, Y0 = bottomNdc;
  Vec3 P[4];
  for(int i = 0; i < 4; i++){
    float px = ((nx[i] - mnx) * k + X0) * zz[i] * tanHalf * aspect + bx;
    float py = ((ny[i] - mny) * k + Y0) * zz[i] * tanHalf + by;
    P[i] = lastEye + lastFwd * zz[i] + lastRight * px + lastUp * py;
  }
  Vec3 bl = P[0], br = P[1], tl = P[2], tr = P[3];
  // the render target's origin is bottom-left, so the top corners take v=1
  float v[30] = {
    tl.x, tl.y, tl.z, 0.0f, 1.0f,  tr.x, tr.y, tr.z, 1.0f, 1.0f,  br.x, br.y, br.z, 1.0f, 0.0f,
    tl.x, tl.y, tl.z, 0.0f, 1.0f,  br.x, br.y, br.z, 1.0f, 0.0f,  bl.x, bl.y, bl.z, 0.0f, 0.0f };
  glUseProgram(devProg);
  glUniformMatrix4fv(glGetUniformLocation(devProg, "uVP"), 1, GL_FALSE, lastVP.m);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, devCol);
  glUniform1i(glGetUniformLocation(devProg, "uTex"), 0);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(devVao);
  glBindBuffer(GL_ARRAY_BUFFER, devVbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
}

void Game::ensureMsTarget(int w, int h){
#ifdef MAZE_GLES2
  // ES 2.0 has no multisample renderbuffers and no blit resolve: render straight into the scene target
  (void)w; (void)h;
  st.aa = 0;
  return;
#endif
  if(w == msW && h == msH && msFbo) return;
  if(!msOk){ st.aa = 0; return; }
  msW = w; msH = h;
  if(!msFbo){ glGenFramebuffers(1, &msFbo); glGenRenderbuffers(1, &msCol); glGenRenderbuffers(1, &msDepth); }
  glBindRenderbuffer(GL_RENDERBUFFER, msCol);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER, msDepth);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msCol);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth);
  // old drivers can refuse a 4x multisample target. If they do, drop to no MSAA and keep going:
  // a game that opens without anti-aliasing beats a game that does not open.
  if(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE){
    fprintf(stderr, "msaa: 4x target incomplete, falling back to no anti-aliasing\n");
    msOk = false;
    st.aa = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::render(){
  {
    static int lastLoggedState = -1;
    if(state != lastLoggedState){
      lastLoggedState = state;
      mazeGameLog("screen: %d", state);
      p->setTouchControls(state == 1);      // the stick and buttons belong to play, not to menus
    }
  }
  {
    static int frameNo = 0;
    if(frameNo < 3){ frameNo++; crumb(frameNo == 1 ? "frame 1 begin" : (frameNo == 2 ? "frame 2 begin" : "frame 3 begin")); }
  }
  // TAB brings the device up into his hand and puts it back down: a third of a second up, a
  // little quicker down, eased at both ends. The canvas is redrawn every frame of the slide, so
  // the readouts and the map keep moving while it travels.
  if(devAnimHold >= 0.0f) devAnim = devAnimHold;
  else {
    float target = mapOpen ? 1.0f : 0.0f;
    float rate = mapOpen ? (1.0f / 0.30f) : (1.0f / 0.24f);
    float dt = (float)std::min(0.10, p->dt);
    if(devAnim < target) devAnim = std::min(target, devAnim + rate * dt);
    else if(devAnim > target) devAnim = std::max(target, devAnim - rate * dt);
  }
  if(peekForce){                       // --peek-shot: hold this exact peek pose for the capture
    int bx = -1, bz = -1;
    for(int z = 2; z + 2 < maze.H && bx < 0; z++)
      for(int x = 2; x + 2 < maze.W; x++)
        if(!maze.isWall(x, z) && maze.isWall(x + 1, z) && !maze.isWall(x, z - 1) && !maze.isWall(x, z - 2)){ bx = x; bz = z; break; }
    if(bx >= 0) pos = Vec3(((float)bx + 1.0f) * CELL - 0.40f, 1.62f, ((float)bz + 0.5f) * CELL);
    yaw = 0.0f; pitch = -0.02f; lean = peekLeanForce;
    if(standPinned){ pos = Vec3(standX, 1.62f, standZ); yaw = standYaw; }   // --stand: an exact pose
    bobX = bobY = bobRoll = 0.0f; hidden = false;
    updateVisibility();
  }

  // menus, panels and the loading splash are opaque screens: drawing the maze behind
  // them cost a full world pass per frame and leaked walls through the slide fades.
  bool guiOnly = (state == 0 || state == 3 || state == 6 || state == 8 || state == 9 || state == 12 || state == 23) || loadT > 0.0f;
  if(guiOnly){
    glBindFramebuffer(GL_FRAMEBUFFER, p->targetFbo());
    glViewport(0, 0, p->width, p->height);
    glClearColor(0.008f, 0.016f, 0.024f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    drawnChunks = 0;
    drawHud();
    return;
  }
  Vec3 fwd(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
  Vec3 right(std::cos(yaw), 0, -std::sin(yaw));
  Vec3 up0 = cross(right, fwd);
  Vec3 eye = pos + right * (lean * (hidden ? 0.34f : 0.62f) * peekRoom() + (hidden ? 0.0f : bobX));
  eye.y += hidden ? 0.0f : (bobY + landDip);
  float roll = -lean * (hidden ? 0.09f : 0.10f) + (hidden ? 0.0f : bobRoll);
  Vec3 up = up0 * std::cos(roll) + right * std::sin(roll);
  Mat4 view = Mat4::lookAt(eye, eye + fwd, up);
  int rw = (int)((float)p->width * st.scale); if(rw < 320) rw = 320;
  int rh = (int)((float)p->height * st.scale); if(rh < 180) rh = 180;
  ensureSceneTarget(rw, rh);
  Mat4 proj = Mat4::perspective(effFov, (float)rw / (float)rh, 0.06f, st.fogFar + 8.0f);
  Mat4 vp = proj * view;
  lastVP = vp; lastEye = eye; lastRight = right; lastUp = up; lastFwd = fwd;
  frustum.fromMatrix(vp);

  if(st.aa){
    ensureMsTarget(rw, rh);
    glBindFramebuffer(GL_FRAMEBUFFER, st.aa ? msFbo : sceneFbo);   // ensureMsTarget may have dropped it
  } else glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  glViewport(0, 0, rw, rh);
  glClearColor(0.02f, 0.03f, 0.045f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  // sky first, depth writes off
  glDepthMask(GL_FALSE);
  glDisable(GL_DEPTH_TEST);
  glUseProgram(skyProg);
  glUniform3f(glGetUniformLocation(skyProg, "uFwd"), fwd.x, fwd.y, fwd.z);
  glUniform3f(glGetUniformLocation(skyProg, "uRight"), right.x, right.y, right.z);
  glUniform3f(glGetUniformLocation(skyProg, "uUp"), up.x, up.y, up.z);
  Vec3 moonDir = Vec3(-0.35f, 0.42f, -0.84f).norm();
  glUniform3f(glGetUniformLocation(skyProg, "uMoonDir"), moonDir.x, moonDir.y, moonDir.z);
  glUniform1f(glGetUniformLocation(skyProg, "uTanHalf"), std::tan(effFov * 3.14159265f / 360.0f));
  glUniform1f(glGetUniformLocation(skyProg, "uAspect"), (float)rw / (float)rh);
#ifdef MAZE_GLES2
  glBindVertexArray(blitVao);
  glDrawArrays(GL_TRIANGLES, 0, 6);
#else
  glBindVertexArray(skyVao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
#endif
  glBindVertexArray(0);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);

  // Culling stays OFF for the whole scene pass. The floor quad and the device panel are wound the
  // other way round from the room walls, so back-face culling hides both of them: that is what
  // turned the ground black and made the device disappear in v3.19.11.
  glDisable(GL_CULL_FACE);
  glUseProgram(worldProg);
  glUniformMatrix4fv(glGetUniformLocation(worldProg, "uVP"), 1, GL_FALSE, vp.m);
  glUniform3f(glGetUniformLocation(worldProg, "uCam"), eye.x, eye.y, eye.z);
  Vec3 torchPos = eye;
  glUniform3f(glGetUniformLocation(worldProg, "uTorchPos"), torchPos.x, torchPos.y - 0.12f, torchPos.z);
  glUniform3f(glGetUniformLocation(worldProg, "uTorchDir"), fwd.x, fwd.y, fwd.z);
  glUniform3f(glGetUniformLocation(worldProg, "uMoonDir"), moonDir.x, moonDir.y, moonDir.z);
  glUniform3f(glGetUniformLocation(worldProg, "uFogColor"), 0.004f, 0.007f, 0.012f);
  glUniform1f(glGetUniformLocation(worldProg, "uTorchOn"), (torchOn && state != 0) ? 1.0f : 0.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uTorchRange"), 22.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uFogNear"), 2.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uFogFar"), st.fogFar);
  glUniform1f(glGetUniformLocation(worldProg, "uAmbient"), 0.42f);
  glUniform1f(glGetUniformLocation(worldProg, "uFlashAmt"), ultraFlashEnv());
  glUniform1f(glGetUniformLocation(worldProg, "uBright"), st.brightness);
  glUniform1i(glGetUniformLocation(worldProg, "uTex"), 0);
  glUniform3f(glGetUniformLocation(worldProg, "uTintCol"), 1.0f, 1.0f, 1.0f);

  // floor
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, floorTex);
  glUniform1f(glGetUniformLocation(worldProg, "uTint"), 1.0f);
  glBindVertexArray(floorVao);
  glDrawArrays(GL_TRIANGLES, 0, 6);

  // walls: frustum + grid visibility
  glBindTexture(GL_TEXTURE_2D, wallTex);
  drawnChunks = 0;
  for(auto& ch : chunks){
    bool vis = false;
    for(int c : ch.cells){ if(visible[c]){ vis = true; break; } }
    if(!vis) continue;
    if(!frustum.boxVisible(ch.center.x, ch.center.y, ch.center.z, ch.half, WALL_H * 0.5f + 0.2f, ch.half)) continue;
    glBindVertexArray(ch.vao);
    glDrawArrays(GL_TRIANGLES, 0, ch.count);
    drawnChunks++;
  }
  glBindVertexArray(0);
  drawProps(vp, fwd);

  // the handheld goes into the scene, not on top of it: that way the screen effects (grain,
  // grading, vignette, curvature, bloom) land on the device too
  if(mapOpen || devAnim > 0.001f){
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    ensureDevTarget(512, 436);
    glBindFramebuffer(GL_FRAMEBUFFER, devFbo);
    glViewport(0, 0, 512, 436);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ui.setScale(1.0f);                       // the device has its own canvas: never the HUD scale
    drawDevice(512.0f, 436.0f);
    ui.flush(512, 436);
    glDisable(GL_SCISSOR_TEST);              // drawDevice clips the panel contents to the slab
    ui.setScale(uiScaleNow());
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(0, 0, rw, rh);
    drawDevice3D();
  }

  // The pack bar belongs in the picture, not on top of it: it is drawn into the scene image here,
  // before the multisample resolve and before the effect pass, so the grain, the wobble, the
  // scanlines and the colour bleed land on it exactly the way they land on the device.
  if(state == 1 && !g_hudOff){
    glViewport(0, 0, rw, rh);
    glDisable(GL_DEPTH_TEST);
    ui.setScale(1.0f);
    ui.totalVerts = 0;
    drawInventory((float)rw, (float)rh);
    ui.flush(rw, rh);
    ui.setScale(uiScaleNow());
    glEnable(GL_DEPTH_TEST);
  }

  // resolve the multisample target first when antialiasing is on
  if(st.aa){
    glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneFbo);
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, rw, rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  // upscale the scaled render target to the window, then draw the HUD at full resolution.
  // With any screen effect on, the upscale happens inside the effect pass instead.
  if(st.anyFx() || ultraFlashEnv() > 0.0f){
    ensurePostTarget(rw, rh);
    glBindFramebuffer(GL_FRAMEBUFFER, postFbo);
    glViewport(0, 0, rw, rh);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(fxProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneCol);
    glUniform1i(glGetUniformLocation(fxProg, "uScene"), 0);
    glUniform1f(glGetUniformLocation(fxProg, "uTime"), timeSec);
    glUniform1f(glGetUniformLocation(fxProg, "uAspect"), (float)rw / (float)std::max(1, rh));
    glUniform1f(glGetUniformLocation(fxProg, "uCurve"), st.fxOn[7] ? st.fxAmt[7] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uVig"), st.fxOn[0] ? st.fxAmt[0] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uChroma"), st.fxOn[1] ? st.fxAmt[1] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uGrain"), st.fxOn[2] ? st.fxAmt[2] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uFog"), st.fxOn[3] ? st.fxAmt[3] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uGrade"), st.fxOn[4] ? st.fxAmt[4] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uVhs"), st.fxOn[5] ? st.fxAmt[5] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uBloom"), st.fxOn[6] ? st.fxAmt[6] : 0.0f);
    glUniform1f(glGetUniformLocation(fxProg, "uFlash"), ultraFlashEnv() * 1.15f);
    glUniform2f(glGetUniformLocation(fxProg, "uFlashPos"), 0.5f, 0.5f);
#ifdef MAZE_GLES2
    glBindVertexArray(blitVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
#else
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
#endif
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
#ifdef MAZE_GLES2
    presentToTarget(p, blitProg, blitVao, postCol);
  } else {
    presentToTarget(p, blitProg, blitVao, sceneCol);
  }
#else
    glBindFramebuffer(GL_READ_FRAMEBUFFER, postFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->targetFbo());
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, p->width, p->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, p->targetFbo());
  } else {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->targetFbo());
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, p->width, p->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, p->targetFbo());
  }
#endif
  glViewport(0, 0, p->width, p->height);

  if(!g_hudOff) drawHud();
}

// ---------------------------------------------------------------- menu chrome
// unbroken line from the eye to a point on the floor? walls block it
bool Game::seesPoint(float x, float z, float maxDist){
  float off = lean * (hidden ? 0.34f : 0.62f) * peekRoom();
  float ex = pos.x + std::cos(yaw) * off, ez = pos.z - std::sin(yaw) * off;
  float dx = x - ex, dz = z - ez;
  float len = std::sqrt(dx * dx + dz * dz);
  if(len < 0.01f) return true;
  if(len > maxDist) return false;
  float ux = dx / len, uz = dz / len;
  int lx = -1, lz = -1;
  for(float t = 0.30f; t < len - 0.20f; t += 0.28f){
    int cx = (int)((pos.x + ux * t) / CELL), cz = (int)((pos.z + uz * t) / CELL);
    if(cx == lx && cz == lz) continue;
    lx = cx; lz = cz;
    if(maze.isWall(cx, cz)) return false;
  }
  return true;
}

// put the room item in the first free slot. The key press and the verifier both come through here.
bool Game::takeRoomItem(int idx){
  if(idx < 0 || idx >= (int)roomItems.size()) return false;
  if(roomItems[idx].taken) return false;
  const int kind = roomItems[idx].kind;
  CrashLog::doing("takeRoomItem idx=%d kind=%d pack=%d,%d,%d,%d", idx, kind, inv[0], inv[1], inv[2], inv[3]);
  if(kind < 0 || kind >= IT_COUNT){
    // an empty piece. Eight of the ten in a room are empty, so this is the common case, and it
    // used to index ITEM_NAME[-1]: an out-of-bounds pointer read that crashed now and then.
    roomItems[idx].open = true;
    roomItems[idx].taken = true;
    toast("NOTHING IN THIS ONE");
    return true;
  }
  int free = -1;
  for(int i = 0; i < 4; i++) if(inv[i] < 0){ free = i; break; }
  if(free < 0){
    // the pack is full: the piece stays shut and the item stays in it, so nothing is lost
    toast("THE PACK IS FULL");
    return false;
  }
  inv[free] = kind;
  roomItems[idx].taken = true;
  roomItems[idx].open = true;
  audio.key();
  char tb2[64]; snprintf(tb2, sizeof tb2, "%s TAKEN", ITEM_NAME[kind]); toast(tb2);
  return true;
}

bool Game::aimedAt(float x, float z, float maxCos){
  float dx = x - pos.x, dz = z - pos.z;
  float len = std::sqrt(dx * dx + dz * dz);
  if(len < 1e-4f) return true;
  float fx = -std::sin(yaw), fz = -std::cos(yaw);
  return (dx / len) * fx + (dz / len) * fz >= maxCos;
}

void Game::glow(float cx, float cy, float rad, float r, float g, float b, float a){
  // one falloff fan instead of twelve nested discs: same soft look, a twelfth of the
  // full-screen blending. This is what made the menus slower than the game.
  ui.discFade(cx, cy, rad, r, g, b, a * 0.80f, 44);
  ui.discFade(cx, cy, rad * 0.55f, r, g, b, a * 0.45f, 36);
}


// ---------------------------------------------------------------------------
// css motion: eased 0..1 values per element, and the screen slide
// ---------------------------------------------------------------------------
float Game::animStep(int id, bool target, float rate){
  if((int)animV.size() <= id) animV.resize((size_t)id + 1, 0.0f);
  float& v = animV[(size_t)id];
  float dt = clampf((float)p->dt, 0.0f, 0.1f);
  float k = 1.0f - std::exp(-rate * dt);
  v += ((target ? 1.0f : 0.0f) - v) * k;
  return v;
}

void Game::goScreen(int to, bool up){
  if(transTo >= 0) return;                 // one slide at a time, as in the web build
  transFrom = state; transTo = to; transUp = up; transT = 0.0f;
}

// ---------------------------------------------------------------------------
// v3 chrome: one helper per element the browser build styles in CSS
// ---------------------------------------------------------------------------
static void vgrad(UiBatch& ui, float x, float y, float w, float h,
                  float r0, float g0, float b0, float r1, float g1, float b1, float a, int bands = 40){
  for(int i = 0; i < bands; i++){
    float t0 = (float)i / (float)bands, t1 = (float)(i + 1) / (float)bands;
    float r = r0 + (r1 - r0) * (t0 + t1) * 0.5f, g = g0 + (g1 - g0) * (t0 + t1) * 0.5f, b = b0 + (b1 - b0) * (t0 + t1) * 0.5f;
    ui.quad(x, y + h * t0, w, h * (t1 - t0) + 0.6f, r, g, b, a);
  }
}

void Game::cardBox(float x, float y, float w, float h, float a){
  // .hudCard: rgba(12,18,23,.78) -> rgba(5,8,11,.68), 1px rgba(255,255,255,.07)
  vgrad(ui, x, y, w, h, 0.047f, 0.071f, 0.090f, 0.020f, 0.031f, 0.043f, 0.76f * a, 10);
  ui.frame(x, y, w, h, 1.0f, 1.0f, 1.0f, 1.0f, 0.07f * a);
}

void Game::panelBox(float x, float y, float w, float h){
  // .panel: gradient #18151a -> #0c0b0e with a border and a deep drop shadow
  for(int k = 8; k >= 1; k--) ui.quad(x - (float)k * 3.0f, y - (float)k * 3.0f + 10.0f, w + (float)k * 6.0f, h + (float)k * 6.0f, 0, 0, 0, 0.045f);
  vgrad(ui, x, y, w, h, 0.071f, 0.082f, 0.094f, 0.031f, 0.039f, 0.051f, 0.98f, 16);
  ui.frame(x, y, w, h, 1.0f, 0.204f, 0.176f, 0.204f, 1.0f);
  ui.quad(x + 1, y + 1, w - 2, 1, 1.0f, 1.0f, 1.0f, 0.04f);
}

void Game::paperBox(float x, float y, float w, float h, float tilt){
  // #mapPaper / #notePaper: linear-gradient(170deg,#d9d0b6,#bcb29a)
  // #notePaper also carries transform:rotate(-.8deg); tilt != 0 reproduces it band by band.
  if(tilt == 0.0f){
    ui.quad(x - 6, y + 12, w + 12, h, 0, 0, 0, 0.35f);
    vgrad(ui, x, y, w, h, 0.851f, 0.816f, 0.714f, 0.737f, 0.698f, 0.604f, 1.0f, 72);
    ui.frame(x, y, w, h, 1.0f, 0.416f, 0.376f, 0.314f, 1.0f);
    return;
  }
  float cx = x + w * 0.5f, cy = y + h * 0.5f;
  ui.quadRot(cx, cy + 12.0f, w + 12.0f, h, tilt, 0, 0, 0, 0.35f);
  const int B = 24;
  for(int i = 0; i < B; i++){
    float t = ((float)i + 0.5f) / (float)B;
    ui.quadRot(cx, y + h * t, w, h / (float)B + 1.0f, tilt,
               0.851f + (0.737f - 0.851f) * t, 0.816f + (0.698f - 0.816f) * t, 0.714f + (0.604f - 0.714f) * t, 1.0f);
  }
  float t2 = tilt * 0.0174533f, c2 = std::cos(t2), s2 = std::sin(t2);
  auto edge = [&](float ex, float ey, float ew, float eh){
    float lx = ex - cx, ly = ey - cy;
    ui.quadRot(cx + lx * c2 - ly * s2, cy + lx * s2 + ly * c2, ew, eh, tilt, 0.416f, 0.376f, 0.314f, 1.0f);
  };
  edge(cx, y, w, 1.0f); edge(cx, y + h, w, 1.0f);
  edge(x, cy, 1.0f, h); edge(x + w, cy, 1.0f, h);
}


// ---------------------------------------------------------------------------
// The handheld unit (TAB): a local scanner, not the whole map. It shows the cells
// around you and the keys it can see. There are no arrows anywhere on it - every
// marker is a plain shape. Keys, batteries and the way out live here now, not on the HUD.
// ---------------------------------------------------------------------------
// which carved room a point is inside, or -1 in a corridor
int Game::roomAt(float x, float z){
  int cx = (int)(x / CELL), cz = (int)(z / CELL);
  for(int r = 0; r < (int)maze.rooms.size() && r < 64; r++){
    const Maze::Room& rm = maze.rooms[r];
    if(cx >= rm.x && cx < rm.x + rm.w && cz >= rm.z && cz < rm.z + rm.h) return r;
  }
  return -1;
}

// ten pieces in every big room, on floor cells, never in a wall and never on a doorway cell.
// Every piece stands against a wall and faces into the room. Two of the ten hold an item and
// the rest are empty, and one of the five kinds is a bed, which is where he hides.
void Game::spawnOneRoom(int r){
  if(r < 0 || r >= (int)maze.rooms.size() || r >= 64) return;
  const Maze::Room& rm = maze.rooms[r];
  if(rm.w < 4 || rm.h < 4 || rm.w * rm.h < 20) { roomLeft[r] = 0; return; }   // big rooms only
  const int want = 10;
  int firstNew = (int)roomItems.size();
  // a cell a piece may stand on: floor, not a dead end, not on a doorway cell, and 2 m clear of
  // every piece already placed. pass 0 wants a wall to stand against, pass 1 is free-standing.
  auto eligible = [&](int cx, int cz, bool wallOnly, float& fx, float& fz) -> bool {
    if(cx < 1 || cz < 1 || cx >= maze.W - 1 || cz >= maze.H - 1) return false;
    if(maze.isWall(cx, cz)) return false;
    float x = ((float)cx + 0.5f) * CELL, z = ((float)cz + 0.5f) * CELL;
    for(auto& it : roomItems) if(std::fabs(it.x - x) < 2.0f && std::fabs(it.z - z) < 2.0f) return false;
    int wl = maze.isWall(cx - 1, cz) ? 1 : 0, wr = maze.isWall(cx + 1, cz) ? 1 : 0;
    int wu = maze.isWall(cx, cz - 1) ? 1 : 0, wd = maze.isWall(cx, cz + 1) ? 1 : 0;
    int walls = wl + wr + wu + wd;
    if(walls >= 3) return false;          // a dead end: never put furniture in the way of it
    // a doorway is a cell on the room's outline whose outward neighbour is floor, i.e. the room
    // opens into a corridor there. At CELL 3 m, skipping the doorway cell keeps every piece at
    // least 3 m from the opening, which is the 1 m clearance with room to spare.
    if(cx == rm.x && !maze.isWall(cx - 1, cz)) return false;
    if(cx == rm.x + rm.w - 1 && !maze.isWall(cx + 1, cz)) return false;
    if(cz == rm.z && !maze.isWall(cx, cz - 1)) return false;
    if(cz == rm.z + rm.h - 1 && !maze.isWall(cx, cz + 1)) return false;
    if(walls == 0 && wallOnly) return false;
    if(walls > 0){
      if(wl) fx = 1.0f; else if(wr) fx = -1.0f;
      if(fx == 0.0f){ if(wu) fz = 1.0f; else if(wd) fz = -1.0f; }
    } else {
      // standing free in the middle of the hall, so face the middle of the room
      float cxm = ((float)rm.x + rm.w * 0.5f) * CELL, czm = ((float)rm.z + rm.h * 0.5f) * CELL;
      float dx = cxm - x, dz = czm - z;
      if(std::fabs(dx) >= std::fabs(dz)) fx = (dx >= 0.0f) ? 1.0f : -1.0f;
      else fz = (dz >= 0.0f) ? 1.0f : -1.0f;
    }
    return true;
  };
  int placed = 0;
  for(int pass = 0; pass < 2 && placed < want; pass++){
    int stall = 0;
    for(int tries = 0; tries < 3000 && placed < want && stall < 500; tries++){
      int cx = rm.x + (int)(frand() * (float)rm.w);
      int cz = rm.z + (int)(frand() * (float)rm.h);
      float fx = 0.0f, fz = 0.0f;
      if(!eligible(cx, cz, pass == 0, fx, fz)){ stall++; continue; }
      RoomItem it;
      it.x = ((float)cx + 0.5f) * CELL; it.z = ((float)cz + 0.5f) * CELL;
      it.fx = fx; it.fz = fz;
      it.taken = false; it.open = false; it.openT = 0.0f;
      int ty = (int)(frand() * 5.0f);
      it.type = ty < 0 ? 0 : (ty > 4 ? 4 : ty);
      it.kind = -1;                        // empty until the two items are handed out below
      roomItems.push_back(it);
      placed++;
      stall = 0;
    }
  }
  // exactly two items in the room, one each on two of the pieces that are not beds
  {
    int holders[16]; int nh = 0;
    for(int i = firstNew; i < (int)roomItems.size() && nh < 16; i++)
      if(roomItems[i].type != 4) holders[nh++] = i;
    for(int k = 0; k < 2 && nh > 0; k++){
      int j = (int)(frand() * (float)nh);
      if(j < 0) j = 0; if(j >= nh) j = nh - 1;
      int idx = holders[j];
      holders[j] = holders[--nh];
      int kd = (int)(frand() * (float)IT_COUNT);
      if(kd < 0 || kd >= IT_COUNT) kd = IT_BATTERY;
      roomItems[idx].kind = kd;
    }
  }
  roomLeft[r] = placed;
  roomRegenT[r] = 0.0f;
}

void Game::spawnRoomItems(bool all){
  roomItems.clear();
  for(int r = 0; r < 64; r++){ roomRegenT[r] = 0.0f; roomLeft[r] = 0; }
  if(!all) return;
  for(int r = 0; r < (int)maze.rooms.size() && r < 64; r++) spawnOneRoom(r);
}

// a room refills one minute after it is emptied, and never while he is standing in it
void Game::updateRoomItems(float dt){
  for(auto& it : roomItems) if(it.open && it.openT < 1.0f) it.openT = std::min(1.0f, it.openT + dt * 3.2f);
  int here = roomAt(pos.x, pos.z);
  for(int r = 0; r < (int)maze.rooms.size() && r < 64; r++){
    if(roomRegenT[r] > 0.0f){
      if(r != here){
        roomRegenT[r] -= dt;
        if(roomRegenT[r] <= 0.0f){
          roomRegenT[r] = 0.0f;
          // clear the room out completely, taken or not, so the refill does not stack a second ten on top
          roomItems.erase(std::remove_if(roomItems.begin(), roomItems.end(), [&](const RoomItem& it){
            const Maze::Room& rm = maze.rooms[r];
            int cx = (int)(it.x / CELL), cz = (int)(it.z / CELL);
            return cx >= rm.x && cx < rm.x + rm.w && cz >= rm.z && cz < rm.z + rm.h;
          }), roomItems.end());
          spawnOneRoom(r);
        }
      }
    } else {
      // nothing left in there? start its clock
      const Maze::Room& rm = maze.rooms[r];
      int left = 0;
      for(auto& it : roomItems){
        if(it.taken || it.kind < 0) continue;         // empty pieces are not what a room is worth
        int cx = (int)(it.x / CELL), cz = (int)(it.z / CELL);
        if(cx >= rm.x && cx < rm.x + rm.w && cz >= rm.z && cz < rm.z + rm.h) left++;
      }
      if(roomLeft[r] > 0 && left == 0) roomRegenT[r] = 60.0f;
    }
  }
}

void Game::drawInventory(float W, float H){
  if(g_itemCard >= 0) return;   // capture only: no pack bar over the item card
#ifdef MAZE_GLES2
  if(!showPack) return;          // the INV button on the glass hides it for a clean view
#endif
  // 74 px was too big on screen: 58 px a slot, 6 px between them, so the whole bar is 250 px
  // wide instead of 320, and every label still fits inside its slot.
#ifdef MAZE_GLES2
  // On the phone the bar is sized from the screen instead of from a fixed pixel count, so it stays a
  // narrow strip along the bottom edge whatever the render scale is.
  float cw = mobileui::packSlot * W, chh = cw, gap = mobileui::packGap * W;
  float total = cw * 4.0f + gap * 3.0f;
  float x0 = (W - total) * 0.5f, y0 = H - mobileui::packBottom * H - chh;
  const float k = cw / 58.0f;                 // the desktop design was drawn at 58 px a slot
#else
  float cw = 58.0f, chh = 58.0f, gap = 6.0f;
  float total = cw * 4.0f + gap * 3.0f;
  float x0 = (W - total) * 0.5f, y0 = H - 84.0f;   // low on the glass: the middle of the frame is where the other player stands
  const float k = 1.0f;
#endif
  for(int i = 0; i < 4; i++){
    float x = x0 + (float)i * (cw + gap);
    bool sel = (i == invSel);
    ui.quad(x, y0, cw, chh, 0.075f, 0.088f, 0.105f, 0.97f);
    ui.frame(x, y0, cw, chh, (sel ? 2.5f : 2.0f) * k, sel ? 1.00f : 0.70f, sel ? 0.86f : 0.78f, sel ? 0.40f : 0.88f, 1.0f);
    char nb[8]; snprintf(nb, sizeof nb, "%d", i + 1);
    ui.text(x + 4.0f * k, y0 + 3.0f * k, nb, PXS(8.5f * k), 0.80f, 0.86f, 0.94f);
    int it = inv[i];
    if(it < 0) continue;
    const char* nm = ITEM_NAME[it];
    float tr = (it == IT_FLASH) ? 0.78f : (it == IT_ENERGY ? 0.55f : (it == IT_BOTTLE ? 0.55f : 0.85f));
    float tg = (it == IT_FLASH) ? 0.42f : (it == IT_ENERGY ? 0.85f : (it == IT_BOTTLE ? 0.75f : 0.85f));
    float tb = (it == IT_FLASH) ? 1.00f : (it == IT_ENERGY ? 0.35f : (it == IT_BOTTLE ? 0.55f : 0.55f));
    ui.disc(x + cw * 0.5f, y0 + 19.0f * k, 9.5f * k, tr, tg, tb, 0.95f, 16);
    ui.textTrackedCentered(x + cw * 0.5f, y0 + 33.0f * k, ITEM_SHORT[it], PXS(9.5f * k), 1.0f, 1.00f, 1.00f, 1.00f);
  }
  if(boostT > 0.0f){
    char bb[32]; snprintf(bb, sizeof bb, "ENERGY %ds", (int)(boostT + 0.5f));
    ui.textTrackedCentered(W * 0.5f, y0 - 20.0f * k, bb, PXS(12.0f * k), 1.4f, 0.55f, 0.95f, 0.60f);
  }
}

#ifdef MAZE_GLES2
// The phone has no keyboard, so the controls are on the glass. The table lives in mobileui.h and the
// platform hit-tests the same entries, so what is drawn is exactly what answers a finger.
void Game::drawTouchControls(float W, float H, float uis){
  const float R = std::min(W, H);   // radii are a fraction of the short side, the same numbers the platform uses
  const mobileui::Layout& L = mobileui::live();   // what the editor moved, what the platform hit-tests
  auto discAt = [&](float cx, float cy, float r, float cr, float cg, float cb, float ca){
    ui.disc(cx, cy, r, cr, cg, cb, ca, 40);
  };
  for(int i = 0; i < mobileui::buttonCount; i++){
    const mobileui::Btn& b = mobileui::buttons[i];
    float cx = L.x[i + 1] * W, cy = L.y[i + 1] * H, r = L.r[i + 1] * R;
    bool lit = false;
    if(b.action == mobileui::A_LIGHT) lit = torchOn;
    else if(b.action == mobileui::A_MAP) lit = mapOpen;
    else if(b.action == mobileui::A_INV) lit = showPack;
    discAt(cx, cy, r, lit ? 0.92f : 0.62f, lit ? 0.96f : 0.70f, lit ? 1.00f : 0.80f, 0.26f);
    discAt(cx, cy, r * 0.86f, 0.05f, 0.06f, 0.08f, 0.62f);
    discAt(cx, cy, r * 0.78f, 0.08f, 0.10f, 0.13f, 0.55f);
    // the label follows the button: it never shrinks with a small GUI scale, which made it unreadable
    const float lu = (uis < 1.0f) ? 1.0f : uis;
    ui.textTrackedCentered(cx, cy - PXS(9.0f * lu) * 0.55f, b.label, PXS(9.0f * lu), 1.0f, 0.94f, 0.97f, 1.00f);
  }
  {
    float cx = L.x[0] * W, cy = L.y[0] * H, r = L.r[0] * R;
    discAt(cx, cy, r, 0.62f, 0.70f, 0.80f, 0.22f);
    discAt(cx, cy, r * 0.94f, 0.05f, 0.06f, 0.08f, 0.42f);
    float kx = (p->in.down['D'] ? 1.0f : 0.0f) - (p->in.down['A'] ? 1.0f : 0.0f);
    float ky = (p->in.down['S'] ? 1.0f : 0.0f) - (p->in.down['W'] ? 1.0f : 0.0f);
    float len = std::sqrt(kx * kx + ky * ky);
    if(len > 0.01f){ kx /= len; ky /= len; } else { kx = 0.0f; ky = 0.0f; }
    float hx = cx + kx * r * 0.42f, hy = cy + ky * r * 0.42f;
    discAt(hx, hy, r * 0.40f, 0.80f, 0.86f, 0.92f, 0.26f);
    discAt(hx, hy, r * 0.32f, 0.88f, 0.92f, 0.96f, 0.48f);
  }
}
#endif


// ---------------------------------------------------------------- the online menu
// The address he pasted may be the bare address or a whole message around it, so take the token.
static std::string netAddrFromText(const char* t){
  if(!t) return std::string();
  std::string s(t);
  size_t at = s.find("wss://");
  if(at == std::string::npos) at = s.find("ws://");
  if(at == std::string::npos) return std::string();
  s = s.substr(at);
  while(!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
  size_t sp = s.find_first_of(" \t\r\n");
  if(sp != std::string::npos) s = s.substr(0, sp);
  return s;
}

// This machine's address on the local network: a UDP socket pointed at a public address tells us
// which interface the system would use, without sending a single packet.
static bool netLocalIp(char* out, int cap){
  if(out && cap > 0) out[0] = 0;
  net_sock sd = socket(NET_AF_INET, 2 /* SOCK_DGRAM */, 0);
  if(sd == NET_BAD) return false;
  NetAddr a = {};
  a.family = NET_AF_INET;
  a.port = netSwap16(53);
  a.addr = netParseIp("8.8.8.8");
  bool ok = connect(sd, NET_CAST_ADDR(&a), (int)sizeof a) == 0;
  NetAddr b = {};
#ifdef _WIN32
  int bl = (int)sizeof b;
#else
  socklen_t bl = (socklen_t)sizeof b;
#endif
  if(ok) ok = getsockname(sd, NET_CAST_ADDR_MUT(&b), &bl) == 0;
  netCloseSock(sd);
  if(!ok || !b.addr) return false;
  unsigned int ip = b.addr;
  snprintf(out, (size_t)cap, "%u.%u.%u.%u", ip & 255u, (ip >> 8) & 255u, (ip >> 16) & 255u, (ip >> 24) & 255u);
  return true;
}

void Game::tunnelStart(){
  if(tunnel) return;
  std::string exe = std::string(p->assetRoot()) + "cloudflared";
#ifdef _WIN32
  exe += ".exe";
#else
  if(exe.find('/') == std::string::npos) exe = "./" + exe;   // the folder the game was started from
#endif
  FILE* have = fopen(exe.c_str(), "rb");
  if(!have){
    tunnelState = 3;
    onlineMsg = "THE TUNNEL PROGRAM (cloudflared) IS NOT IN THE GAME FOLDER.";
    fprintf(stderr, "tunnel: missing %s\n", exe.c_str());
    return;
  }
  fclose(have);
  fprintf(stderr, "tunnel: starting %s %s\n", exe.c_str(), "tunnel");
  char args[160];
  snprintf(args, sizeof args, "tunnel --url http://127.0.0.1:%d --no-autoupdate", netPort);
  hostAddr.clear(); tunnelTail.clear();
  tunnelTries++;
  tunnelRetryAt = 0;
  tunnel = p->spawnCapture(exe.c_str(), args);
  tunnelState = tunnel ? 1 : 3;
  onlineMsg = tunnel ? "STARTING THE TUNNEL. THIS TAKES A FEW SECONDS."
                     : "THE TUNNEL PROGRAM (cloudflared) IS NOT IN THE GAME FOLDER.";
}

void Game::tunnelPoll(){
  if(!tunnel){ return; }
  // cloudflared logs for as long as it runs. If nobody reads that pipe it fills (64 KB) and the
  // program blocks in write, which stops it forwarding traffic while the process still looks alive:
  // the edge accepts the connection and nothing ever comes back. So drain it every frame, in every
  // state, and keep only the last line.
  for(int i = 0; i < 400; i++){
    char line[512];
    int r = tunnel->readLine(line, sizeof line);
    if(r < 0) break;
    if(r == 0) break;
    std::string ln(line);
    tunnelBytes += (int)ln.size() + 1;
    if(ln.empty()) continue;
    tunnelTail = ln;
    size_t at = ln.find("trycloudflare.com");
    if(at != std::string::npos && hostAddr.empty()){
      size_t h0 = ln.rfind("https://", at);
      if(h0 == std::string::npos) h0 = ln.rfind("http://", at);
      if(h0 != std::string::npos){
        size_t h1 = ln.find_first_of(" \t", h0);
        std::string url = ln.substr(h0, h1 == std::string::npos ? std::string::npos : h1 - h0);
        std::string host = url.substr(url.find("//") + 2);
        hostAddr = "wss://" + host;
        tunnelState = 2;
        fprintf(stderr, "TUNNEL-ADDR %s\n", hostAddr.c_str());
        hostOpen();                       // serve now, not when he presses START PLAYING
        onlineMsg = "THE TUNNEL IS UP. SEND THIS ADDRESS TO YOUR FRIEND, THEN PRESS ENTER.";
      }
    }
  }
  {
    static double beatT = 0;
    double now = netNow();
    if(now - beatT > 5.0){
      beatT = now;
      fprintf(stderr, "tunnel: alive=%d bytes=%d state=%d last=%s\n",
              (int)tunnel->running(), tunnelBytes, tunnelState, tunnelTail.c_str());
    }
  }
  if(tunnelState == 1 && tunnel && !tunnel->running()){
    tunnelState = 3;
    // say it in plain words, and keep the program's own last line so the reason is on screen
    std::string t = tunnelTail;
    size_t sp = t.find("INF ");
    if(sp == std::string::npos) sp = t.find("ERR ");
    if(sp != std::string::npos && sp < 40) t = t.substr(sp + 4);
    if(t.size() > 95) t = t.substr(0, 95);
    if(tunnel){ tunnel->kill(); delete tunnel; tunnel = nullptr; }
    if(tunnelTries < 3){
      tunnelRetryAt = netNow() + 20.0;
      onlineMsg = "THE TUNNEL DID NOT COME UP. TRYING AGAIN IN 20 SECONDS.";
    } else {
      onlineMsg = "THE TUNNEL DID NOT COME UP. WAIT A MINUTE, THEN PRESS ENTER TO TRY AGAIN.";
    }
    if(!t.empty()) onlineMsg += " " + t;
    fprintf(stderr, "tunnel: failed try %d: %s\n", tunnelTries, onlineMsg.c_str());
  }
}

void Game::tunnelStop(){
  if(tunnel){ tunnel->kill(); delete tunnel; tunnel = nullptr; }
  tunnelState = 0; hostAddr.clear();
}

// the port and the world open the moment the tunnel is up: a friend can join while the host is
// still reading the address off the screen, without anyone pressing anything
void Game::hostOpen(){
  if(hostReady) return;
  if(!g_netSrv){ onlineMsg = "THE NETWORK IS NOT READY IN THIS BUILD."; return; }
  if(!g_netSrv->listening() && !g_netSrv->listen(netPort, true)){
    onlineMsg = "THE GAME COULD NOT OPEN ITS PORT. CLOSE ANY OTHER COPY AND TRY AGAIN.";
    return;
  }
  netIsHost = true; netIsClient = false;
  int was = state;
  startRun(false);                        // the world and the seed the guest will be told to build
  state = was;                            // the HOST screen keeps its address until he presses ENTER
  pos = Vec3((maze.spawnX + 0.5f) * CELL, 1.62f, (maze.spawnZ + 0.5f) * CELL);
  hostReady = true;
  fprintf(stderr, "host: serving on port %d, the run is live\n", netPort);
  mazeGameLog("host: listening on port %d on every interface, clients now %d", netPort, g_netSrv->clientCount());
  {
    char ip[64];
    if(netLocalIp(ip, sizeof ip)) mazeGameLog("host: give the other player ws://%s:%d", ip, netPort);
    mazeGameLog("host: socket is listening: %s - the next line to look for is 'srv: accept id=1', which only appears if a connection actually reached this machine", g_netSrv->listening() ? "yes" : "NO");
  }
}

void Game::startHostSession(){
  hostOpen();
  if(!hostReady) return;
  state = 1;
}

void Game::startJoinSession(){
  mazeGameLog("join: starting with '%s'", joinAddr.c_str());
  if(!g_netCli){ mazeGameLog("join: no client in this build"); onlineMsg = "THE NETWORK IS NOT READY IN THIS BUILD."; return; }
  std::string url = joinAddr;
  if(url.rfind("https://", 0) == 0) url = "wss://" + url.substr(8);
  else if(url.rfind("http://", 0) == 0) url = "ws://" + url.substr(7);
  if(url.rfind("wss://", 0) != 0 && url.rfind("ws://", 0) != 0){
    mazeGameLog("join: rejected, '%s' is not a ws:// or wss:// address", url.c_str());
    onlineMsg = "THAT DOES NOT LOOK LIKE AN ADDRESS. IT SHOULD START WITH wss://";
    return;
  }
  mazeGameLog("join: using '%s'", url.c_str());
  netIsClient = true; netIsHost = false;
  joining = true; joinT0 = netNow();
  onlineMsg = "CONNECTING TO YOUR FRIEND. THIS CAN TAKE A FEW SECONDS.";
  bool started = g_netCli->connectToUrl(url.c_str());
  mazeGameLog("join: connectToUrl returned %d", (int)started);
  if(!started){
    joining = false;
    onlineMsg = "THAT ADDRESS DID NOT WORK. CHECK IT AND TRY AGAIN.";
  }
}

void Game::onlineInput(){
  Input& in = p->in;
  if(state == 20){
    if(in.pressed[KEY_TAB]) nameFocus = !nameFocus;
    if(nameFocus){
      for(char c : in.textIn) if((unsigned char)c >= 32 && (unsigned char)c < 127 && netPlayerName.size() < 14) netPlayerName += c;
      if(in.pressed[KEY_BACKSPACE] && !netPlayerName.empty()) netPlayerName.pop_back();
      if(in.pressed[KEY_ENTER] || in.pressed[KEY_ESC] || in.pressed[KEY_TAB]) nameFocus = false;
      return;                                   // while the box has the typing, the menu keys stay still
    }
    if(in.pressed[KEY_DOWN] || in.pressed[KEY_S]) onlineSel = (onlineSel + 1) % 3;
    if(in.pressed[KEY_UP] || in.pressed[KEY_W]) onlineSel = (onlineSel + 2) % 3;
    if(in.pressed[KEY_ESC]){ state = 0; return; }
    if(in.pressed[KEY_ENTER]){
      if(onlineSel == 0){ state = 21; onlineMsg.clear(); tunnelTries = 0; tunnelStart(); }
      else if(onlineSel == 1){ state = 22; joinAddr.clear(); onlineMsg = "TYPE OR PASTE THE ADDRESS YOUR FRIEND SENT YOU."; }
      else state = 0;
    }
    return;
  }
  if(state == 21){
    tunnelPoll();
    if(in.pressed[KEY_ESC]){ tunnelStop(); tunnelTries = 0; hostReady = false; netIsHost = false; state = 20; return; }
    if(tunnelState == 3){
      bool retry = in.pressed[KEY_ENTER] || in.pressed[KEY_R];
      if(tunnelRetryAt > 0 && netNow() > tunnelRetryAt) retry = true;
      if(retry){ tunnelTries = (in.pressed[KEY_ENTER] || in.pressed[KEY_R]) ? 0 : tunnelTries; tunnelStart(); }
      return;
    }
    if(in.pressed[KEY_C] && !hostAddr.empty()){
      p->setClipboardText(hostAddr.c_str());
      onlineMsg = "ADDRESS COPIED. PASTE IT TO YOUR FRIEND.";
    }
    if(in.pressed[KEY_ENTER] && tunnelState == 2) startHostSession();
    return;
  }
  for(char c : in.textIn) if((unsigned char)c >= 32 && joinAddr.size() < 120) joinAddr += c;
  if(in.pressed[KEY_BACKSPACE] && !joinAddr.empty()) joinAddr.pop_back();
  if(in.down[KEY_LCTRL] && in.pressed[KEY_V]){
    char cb[256];
    if(p->clipboardText(cb, sizeof cb) && cb[0]){ joinAddr = cb; onlineMsg = "PASTED. PRESS ENTER TO CONNECT."; }
  }
  if(in.pressed[KEY_ESC]){ state = 20; return; }
  if(in.pressed[KEY_ENTER] && !joinAddr.empty()) startJoinSession();
}

// one place for every menu row on a phone: a thumb needs about 7 mm, and on a 5-inch 720p screen
// that is 64 px of this surface. The desktop keeps the numbers it has always had.
#ifdef MAZE_GLES2
static const float ONLINE_BTN_H = 64.0f;
static const float ONLINE_PITCH  = 74.0f;
static const float MENU_BTN_H    = 64.0f;
static const float TITLE_PITCH   = 74.0f;
static const float STACK_PITCH   = 72.0f;
#else
static const float ONLINE_BTN_H = 44.0f;
static const float ONLINE_PITCH  = 62.0f;
static const float MENU_BTN_H    = 46.0f;
static const float TITLE_PITCH   = 56.0f;
static const float STACK_PITCH   = 54.0f;
#endif

void Game::drawOnline(float W, float H){
  bool msgRoom = true;               // the foot line only draws when the block above left it room
  screenBg(W, H, 1.0f);
  if(state == 20){
    titleBlock(W * 0.5f, H * 0.11f, "ONLINE", "PLAY OVER THE INTERNET WITH ONE FRIEND");
    const char* items[3] = { "HOST", "JOIN", "BACK" };
#ifdef MAZE_GLES2
    const char* subs[3] = { "NEEDS A PC: THE PHONE CANNOT OPEN A TUNNEL", "PASTE YOUR FRIEND'S ADDRESS", "" };
#else
    const char* subs[3] = { "START A GAME AND GET AN ADDRESS TO SEND", "TYPE OR PASTE YOUR FRIEND'S ADDRESS", "" };
#endif
#ifdef MAZE_GLES2
    float by = std::max(H * 0.36f, (H - 3.0f * ONLINE_PITCH) * 0.5f);
#else
    float by = H * 0.42f;
#endif
    for(int i = 0; i < 3; i++){
      float w2 = (i == 2) ? 230.0f : 460.0f;
      float y = by + (float)i * ONLINE_PITCH;
      bool hov = hit(W * 0.5f - w2 * 0.5f, y, w2, ONLINE_BTN_H);
      if(hov) onlineSel = i;
      int kind = (i == 0) ? 1 : (i == 2 ? 2 : 0);
      if(btn3(W * 0.5f, y, w2, items[i], subs[i], kind, onlineSel == i && !hov, ONLINE_BTN_H)){
        mazeGameLog("ui: online row %d (%s) pressed", i, items[i]);
#ifdef MAZE_GLES2
        if(i == 0){ onlineMsg = "HOSTING NEEDS A PC. THE PHONE CAN JOIN A GAME, NOT START ONE."; }
#else
        if(i == 0){ state = 21; onlineMsg.clear(); tunnelTries = 0; tunnelStart(); }
#endif
        else if(i == 1){
          state = 22; joinAddr.clear();
#ifdef MAZE_GLES2
          onlineMsg = "PRESS PASTE FROM CLIPBOARD, THEN CONNECT.";
#else
          onlineMsg = "TYPE OR PASTE THE ADDRESS YOUR FRIEND SENT YOU.";
#endif
        }
        else state = 0;
      }
    }
    // your name: the only thing the other end shows about you, so it is set here, once, for both roles
    {
      float nw = std::min(420.0f, W - 48.0f), nx = W * 0.5f - nw * 0.5f;
      float ny = by + 3.0f * ONLINE_PITCH + 14.0f;
      ui.textTrackedCentered(W * 0.5f, ny, "YOUR NAME - YOUR FRIEND SEES THIS", PXS(11.0f), 1.6f, 0.52f, 0.76f, 0.84f);
      float nb = ny + 20.0f;
      ui.quad(nx, nb, nw, 46.0f, 0.012f, 0.020f, 0.030f, 0.96f);
      ui.frame(nx, nb, nw, 46.0f, 2.0f, 0.44f, 0.93f, 1.0f, nameFocus ? 1.0f : 0.55f);
      std::string nm = netPlayerName.empty() ? std::string("PLAYER") : netPlayerName;
      ui.text(nx + 14.0f, nb + 13.0f, nm.c_str(), PXS(18.0f),
              netPlayerName.empty() ? 0.55f : 0.95f, netPlayerName.empty() ? 0.60f : 0.97f, netPlayerName.empty() ? 0.65f : 1.0f);
      if(nameFocus && std::fmod(timeSec, 1.0f) < 0.5f){
        float cxp = nx + 14.0f + ui.textWidth(nm.c_str(), PXS(18.0f)) + 2.0f;
        ui.quad(cxp, nb + 11.0f, 2.0f, 24.0f, 0.44f, 0.93f, 1.0f, 0.95f);
      }
      if(hit(nx, nb, nw, 46.0f)) nameFocus = true;
      if(!nameFocus)
#ifdef MAZE_GLES2
        ui.textTrackedCentered(W * 0.5f, nb + 54.0f, "TAP THE BOX TO TYPE YOUR NAME", PXS(10.0f), 1.6f, 0.45f, 0.62f, 0.70f);
#else
        ui.textTrackedCentered(W * 0.5f, nb + 54.0f, "TAB OR CLICK THE BOX TO TYPE", PXS(10.0f), 1.6f, 0.45f, 0.62f, 0.70f);
#endif
    }
  } else if(state == 21){
    titleBlock(W * 0.5f, H * 0.075f, "HOST", "KEEP THIS SCREEN OPEN WHILE THE TUNNEL STARTS");
    if(!hostAddr.empty() && (hostAddr.rfind("ws://127.", 0) == 0 || hostAddr.rfind("ws://0.0.0.0", 0) == 0)){
      char lip[64];
      if(netLocalIp(lip, sizeof lip)){ char lb[96]; snprintf(lb, sizeof lb, "ws://%s:%d", lip, netPort); hostAddr = lb; }
    }
    // one column, laid out top to bottom against the height we actually have, so a short window
    // stacks the same rows instead of piling labels on top of each other
    char lan[96] = {0};
    {
      char ip[64];
      if(netLocalIp(ip, sizeof ip)) snprintf(lan, sizeof lan, "ws://%s:%d", ip, netPort);
    }
    bool haveAddr = !hostAddr.empty();
    bool haveName = !netPlayerName.empty();
    bool wifiSeparate = haveAddr && lan[0] && hostAddr != std::string(lan);
    // ---- one vertical flow: every row's height is measured, the next row is placed below it with the
    // same gap, and the whole block is centred in the space under the title. Nothing sits at a fixed
    // offset, so no row can land on another one at any width or height, and a new row cannot break it.
    const float nameH = ui.lineHeight(PXS(12.0f));
    const float statusH = ui.lineHeight(PXS(11.0f));
    const float labelH = ui.lineHeight(PXS(11.0f));
    const float lanH = ui.lineHeight(PXS(20.0f));
    int cc = g_netSrv ? g_netSrv->clientCount() : 0;
    std::string statusStr = cc > 0 ? ((netPeerName.empty() ? std::string("A PLAYER") : netPeerName) + " IS CONNECTED")
                                   : std::string("WAITING - NOBODY HAS REACHED THIS PORT YET");
    // the block's height for a given gap and control size, so a short screen can shrink to fit instead
    // of running under the message line at the foot
    auto blockFor = [&](float g, float b, float bh){
      float h = 0.0f; int n = 0;
      if(haveName){ h += nameH; n++; }
      if(haveAddr){ h += bh; n++; }
      if(hostReady){ h += statusH; n++; }
      if(haveAddr){ h += b; n++; }                       // COPY ADDRESS
      if(wifiSeparate){ h += labelH + lanH + b; n += 3; }
      h += b; n++;                                       // BACK
      if(tunnelState == 2){ h += b; n++; }               // START PLAYING
      if(n > 1) h += g * (float)(n - 1);
      return h;
    };
    float gap = 20.0f, btnH = ONLINE_BTN_H, boxH = 86.0f;
    float titleTop = H * 0.075f, titleH = std::min(156.0f, H * 0.28f);
    float top = titleTop + titleH, bottom = H - 96.0f;  // the message line owns the foot of the screen
    float blockH = blockFor(gap, btnH, boxH);
    // the gap never drops below 14: text needs air above its cap, so a tight screen shrinks the
    // controls first and only then gives up the foot line
    if(blockH > bottom - top){ gap = 14.0f; btnH = ONLINE_BTN_H * 0.82f; blockH = blockFor(gap, btnH, boxH); }
    if(blockH > bottom - top){ gap = 14.0f; btnH = ONLINE_BTN_H * 0.70f; blockH = blockFor(gap, btnH, boxH); }
    if(blockH > bottom - top){                          // very short screen: the rows win, the foot line gives way
      bottom = H - 8.0f; msgRoom = false;
    }
    float y = top + std::max(0.0f, (bottom - top - blockH) * 0.5f);
    if(blockH > bottom - top) y = top;                  // still too tall: start right under the title
    auto next = [&](float h){ y += h + gap; };
    if(haveName){
      std::string you = "YOU ARE " + netPlayerName;
      ui.textTrackedCentered(W * 0.5f, y, you.c_str(), PXS(12.0f), 1.6f, 0.60f, 0.90f, 0.95f);
      next(nameH);
    }
    if(haveAddr){
      float bw = std::min(760.0f, W - 48.0f), bx = W * 0.5f - bw * 0.5f;
      ui.quad(bx, y, bw, boxH, 0.012f, 0.020f, 0.030f, 0.96f);
      ui.frame(bx, y, bw, boxH, 2.0f, 0.44f, 0.93f, 1.0f, 0.95f);
      ui.textTracked(bx + 16.0f, y + 10.0f, "SEND THIS TO YOUR FRIEND", PXS(11.0f), 2.0f, 0.52f, 0.76f, 0.84f);
      ui.text(bx + 16.0f, y + 40.0f, hostAddr.c_str(), PXS(22.0f), 0.98f, 0.99f, 1.0f);
      next(boxH);
    }
    if(hostReady){
      ui.textTrackedCentered(W * 0.5f, y, statusStr.c_str(), PXS(11.0f), 1.4f,
                             cc > 0 ? 0.55f : 0.86f, cc > 0 ? 0.95f : 0.62f, cc > 0 ? 0.60f : 0.36f);
      next(statusH);
    }
    if(haveAddr){
      if(btn3(W * 0.5f, y, 210.0f, "COPY ADDRESS", "", 1, false, btnH)){
        p->setClipboardText(hostAddr.c_str());
        onlineMsg = "ADDRESS COPIED. PASTE IT TO YOUR FRIEND.";
      }
      next(btnH);
    }
    // the same-WiFi address is only worth a second block when it is a different address: with no
    // tunnel the box above already holds it, and two identical strings on one screen reads as a bug
    if(wifiSeparate){
      ui.textTrackedCentered(W * 0.5f, y, "SAME WIFI - NO TUNNEL NEEDED", PXS(11.0f), 1.6f, 0.52f, 0.76f, 0.84f);
      next(labelH);
      ui.textTrackedCentered(W * 0.5f, y, lan, PXS(20.0f), 1.2f, 0.96f, 0.99f, 1.0f);
      next(lanH);
      if(btn3(W * 0.5f, y, 250.0f, "COPY WIFI ADDRESS", "", 1, false, btnH)){
        p->setClipboardText(lan);
        onlineMsg = "WIFI ADDRESS COPIED. IT ONLY WORKS ON THE SAME NETWORK.";
      }
      next(btnH);
    }
    if(btn3(W * 0.5f, y, 230.0f, "BACK", "", 2, false, btnH)){ tunnelStop(); state = 20; }
    next(btnH);
    if(tunnelState == 2 && btn3(W * 0.5f, y, 300.0f, "START PLAYING", "", 1, false, btnH)) startHostSession();
  } else {
    titleBlock(W * 0.5f, H * 0.14f, "JOIN", "PASTE THE ADDRESS YOUR FRIEND SENT YOU");
    std::string you = netPlayerName.empty() ? std::string("YOU ARE PLAYER") : ("YOU ARE " + netPlayerName);
    if(!netHostName.empty()) you += "  -  HOST IS " + netHostName;
    // ---- the same vertical flow as HOST: measured rows, one gap, the block centred in the space
    // between the title and the message line at the foot
    float gap = 20.0f, btnH = ONLINE_BTN_H;
    const float boxH = 54.0f;
    const float nameH = ui.lineHeight(PXS(12.0f));
    auto jblock = [&](float g, float b){
      float h = nameH + g + boxH + g + b + g + b;
#ifdef MAZE_GLES2
      h += g + b;                                           // PASTE FROM CLIPBOARD sits above CONNECT
#endif
      return h;
    };
    float titleTop = H * 0.14f, titleH = std::min(156.0f, H * 0.26f);
    float top = titleTop + titleH, bottom = H - 96.0f;      // the message line owns the foot of the screen
    float blockH = jblock(gap, btnH);
    // the same ladder as HOST: shrink the rows, then give up the foot line, before anything overlaps
    if(blockH > bottom - top){ gap = 14.0f; btnH = ONLINE_BTN_H * 0.82f; blockH = jblock(gap, btnH); }
    if(blockH > bottom - top){ gap = 14.0f; btnH = ONLINE_BTN_H * 0.70f; blockH = jblock(gap, btnH); }
    if(blockH > bottom - top){ bottom = H - 8.0f; msgRoom = false; }
    float y = top + std::max(0.0f, (bottom - top - blockH) * 0.5f);
    if(blockH > bottom - top) y = top;
    ui.textTrackedCentered(W * 0.5f, y, you.c_str(), PXS(12.0f), 1.6f, 0.60f, 0.90f, 0.95f);
    y += nameH + gap;
    float bw = std::min(760.0f, W - 48.0f), bx = W * 0.5f - bw * 0.5f, by = y;
    ui.quad(bx, by, bw, boxH, 0.012f, 0.020f, 0.030f, 0.96f);
    ui.frame(bx, by, bw, boxH, 2.0f, 0.44f, 0.93f, 1.0f, 0.95f);
    std::string shown = joinAddr.empty() ? std::string("wss://") : joinAddr;
    const float avail = bw - 34.0f;
    while(!shown.empty() && ui.textWidth(shown.c_str(), PXS(18.0f)) > avail) shown.erase(shown.begin());
    ui.text(bx + 14.0f, by + 17.0f, shown.c_str(), PXS(18.0f), joinAddr.empty() ? 0.45f : 0.95f, joinAddr.empty() ? 0.50f : 0.97f, joinAddr.empty() ? 0.55f : 1.0f);
    if(std::fmod(timeSec, 1.0f) < 0.5f){
      float cxp = bx + 14.0f + ui.textWidth(shown.c_str(), PXS(18.0f)) + 2.0f;
      ui.quad(cxp, by + 14.0f, 2.0f, 26.0f, 0.44f, 0.93f, 1.0f, 0.95f);
    }
    y += boxH + gap;
#ifdef MAZE_GLES2
    if(btn3(W * 0.5f, y, 340.0f, "PASTE FROM CLIPBOARD", "", 0, false, btnH)){
      mazeGameLog("ui: paste pressed, asking the clipboard");
      char cb[512];
      if(p->clipboardText(cb, sizeof cb)){
        std::string raw(cb);
        std::string got = netAddrFromText(cb);
        mazeGameLog("paste: clipboard %d chars, starts '%s', address '%s'",
                    (int)raw.size(), raw.substr(0, 40).c_str(), got.c_str());
        if(got.empty()) onlineMsg = "THERE IS NO ADDRESS IN THE CLIPBOARD. COPY THE LINE YOUR FRIEND SENT.";
        else { joinAddr = got; onlineMsg = "ADDRESS PASTED. PRESS CONNECT."; }
      } else {
        onlineMsg = "THE CLIPBOARD COULD NOT BE READ. COPY THE LINE YOUR FRIEND SENT.";
      }
    }
    y += btnH + gap;
    if(btn3(W * 0.5f, y, 300.0f, "CONNECT", "", 1, false, btnH)){
      mazeGameLog("ui: connect pressed, box holds '%s' (%d chars)", joinAddr.c_str(), (int)joinAddr.size());
      if(joinAddr.empty()) onlineMsg = "THE BOX IS EMPTY. PRESS PASTE FROM CLIPBOARD FIRST.";
      else startJoinSession();
    }
    y += btnH + gap;
    if(btn3(W * 0.5f, y, 230.0f, "BACK", "", 2, false, btnH)) state = 20;
#else
    if(btn3(W * 0.5f, y, 300.0f, "CONNECT", "", 1, false, btnH) && !joinAddr.empty()) startJoinSession();
    y += btnH + gap;
    if(btn3(W * 0.5f, y, 230.0f, "BACK", "", 2, false)) state = 20;
#endif
  }
  if(!onlineMsg.empty() && (state == 20 || msgRoom))
    ui.textTrackedCentered(W * 0.5f, H - 74.0f, onlineMsg.c_str(), PXS(12.0f), 1.6f, 0.72f, 0.90f, 0.96f);
}

void Game::drawDevice(float W, float H){
  // Layout taken from the reference shot: a dark translucent tablet with a cyan rim light,
  // a header of three badges (red ring, big white counter, red segmented bars) and
  // a purple wireframe maze under it with a red dot for the player.
  const float dw = 452.0f, dh = 404.0f;
  float dx = (W - dw) * 0.5f, dy = (H - dh) * 0.5f;
  const float rad = 22.0f;
  auto rrect = [&](float x, float y, float w, float h, float r, float cr, float cg, float cb, float ca){
    ui.quad(x + r, y, w - 2.0f * r, h, cr, cg, cb, ca);
    ui.quad(x, y + r, r, h - 2.0f * r, cr, cg, cb, ca);
    ui.quad(x + w - r, y + r, r, h - 2.0f * r, cr, cg, cb, ca);
    ui.disc(x + r, y + r, r, cr, cg, cb, ca, 12);
    ui.disc(x + w - r, y + r, r, cr, cg, cb, ca, 12);
    ui.disc(x + r, y + h - r, r, cr, cg, cb, ca, 12);
    ui.disc(x + w - r, y + h - r, r, cr, cg, cb, ca, 12);
  };
  // cyan bloom outside the rim, then the slab itself
  for(int k = 7; k >= 1; k--)
    rrect(dx - (float)k * 2.0f, dy - (float)k * 2.0f, dw + (float)k * 4.0f, dh + (float)k * 4.0f,
          rad + (float)k * 2.0f, 0.34f, 0.88f, 1.0f, 0.012f + 0.008f * (float)(7 - k));
  ui.flush((int)W, (int)H);            // the outer glow goes down first, unclipped
  // everything from here is clipped to the slab, so a badge glow can never spill out over the world
  glEnable(GL_SCISSOR_TEST);
  glScissor((GLint)dx, (GLint)(H - (dy + dh)), (GLsizei)dw, (GLsizei)dh);
  rrect(dx, dy, dw, dh, rad, 0.008f, 0.011f, 0.018f, 0.97f);          // dark glass, nearly opaque so the lines read
  rrect(dx + 4.0f, dy + 4.0f, dw - 8.0f, dh - 8.0f, rad - 4.0f, 0.018f, 0.030f, 0.044f, 0.55f);
  // the rim light: four straight runs plus a ring at each rounded corner
  ui.quad(dx + rad, dy, dw - 2.0f * rad, 2.0f, 0.44f, 0.93f, 1.0f, 0.95f);
  ui.quad(dx + rad, dy + dh - 2.0f, dw - 2.0f * rad, 2.0f, 0.44f, 0.93f, 1.0f, 0.95f);
  ui.quad(dx, dy + rad, 2.0f, dh - 2.0f * rad, 0.44f, 0.93f, 1.0f, 0.95f);
  ui.quad(dx + dw - 2.0f, dy + rad, 2.0f, dh - 2.0f * rad, 0.44f, 0.93f, 1.0f, 0.95f);
  for(int i = 0; i < 4; i++){
    float ccx2 = (i & 1) ? dx + dw - rad : dx + rad;
    float ccy2 = (i & 2) ? dy + dh - rad : dy + rad;
    // just the outer arc of the corner, so the rim runs into the curve without a knob
    for(int k = 0; k < 8; k++){
      float a0 = 3.14159265f * 0.5f * (float)k / 8.0f + (float)((i & 1) ? 1 : 2) * 1.5707963f;
      float a1 = 3.14159265f * 0.5f * (float)(k + 1) / 8.0f + (float)((i & 1) ? 1 : 2) * 1.5707963f;
      float x0 = ccx2 + std::cos(a0) * rad, y0 = ccy2 + std::sin(a0) * rad;
      float x1 = ccx2 + std::cos(a1) * rad, y1 = ccy2 + std::sin(a1) * rad;
      float mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f;
      float ex = x1 - x0, ey = y1 - y0, len = std::sqrt(ex * ex + ey * ey);
      if(len < 0.001f) continue;
      float nx = -ey / len * 1.1f, ny = ex / len * 1.1f;
      UiVert v0{x0 + nx, y0 + ny, 0.44f, 0.93f, 1.0f, 0.95f};
      UiVert v1{x1 + nx, y1 + ny, 0.44f, 0.93f, 1.0f, 0.95f};
      UiVert v2{x1 - nx, y1 - ny, 0.44f, 0.93f, 1.0f, 0.95f};
      UiVert v3{x0 - nx, y0 - ny, 0.44f, 0.93f, 1.0f, 0.95f};
      ui.v.push_back(v0); ui.v.push_back(v1); ui.v.push_back(v2);
      ui.v.push_back(v0); ui.v.push_back(v2); ui.v.push_back(v3);
    }
  }

  // ---- header: the three badges are back, scaled to the small panel. Danger ring on the right,
  // the big key counter in the middle, the noise bars on the left, exactly as the full-size device
  // had them, just tighter.
  const float hy = dy + 10.0f, hh = 58.0f;
  {
    float bcx = dx + dw - 46.0f, bcy = hy + hh * 0.5f, br = 22.0f;
    float dg = clampf((danger - 0.15f) * 2.0f, 0.0f, 1.0f);
    float pulse = 0.82f + 0.18f * std::sin(timeSec * 7.0f);
    float lit = dg * pulse;
    if(lit > 0.05f) ui.discFade(bcx, bcy, br * 2.1f, 1.0f, 0.16f, 0.20f, 0.55f * lit, 20);
    ui.disc(bcx, bcy, br, 0.075f, 0.058f, 0.075f, 0.95f, 20);
    ui.disc(bcx, bcy, br, 0.280f + 0.720f * lit, 0.100f + 0.060f * lit, 0.120f + 0.080f * lit, 1.0f, 20);
    ui.disc(bcx, bcy, br - 4.5f, 0.075f, 0.058f, 0.075f, 1.0f, 20);
    ui.disc(bcx, bcy, br * 0.30f, 0.300f + 0.700f * lit, 0.120f + 0.040f * lit, 0.130f + 0.070f * lit, 1.0f, 14);
  }
  {
    char nb[24];
    snprintf(nb, sizeof nb, "%d", invKeys);
    float nw = ui.trackedWidth(nb, PXS(40.0f), 1.8f);
    ui.textTracked(dx + dw * 0.5f - nw * 0.5f, hy, nb, PXS(40.0f), 1.8f, 0.985f, 0.988f, 1.0f);
    char sb[24];
    snprintf(sb, sizeof sb, "OF %d", keysNeeded);
    ui.textTrackedCentered(dx + dw * 0.5f, hy + 42.0f, sb, PXS(15.0f), 1.1f, 0.870f, 0.930f, 0.980f);
  }
  {
    float rcx = dx + 46.0f, rcy = hy + hh * 0.5f;
    ui.quad(rcx - 25.0f, rcy - 22.0f, 50.0f, 44.0f, 0.070f, 0.055f, 0.070f, 0.95f);
    ui.frame(rcx - 25.0f, rcy - 22.0f, 50.0f, 44.0f, 2.0f, 0.900f, 0.190f, 0.230f, 1.0f);
    int nbar = (int)clampf(noiseLevel * 6.0f + 0.5f, 0.0f, 6.0f);
    for(int i = 0; i < 6; i++){
      bool blit = i < nbar;
      ui.quad(rcx - 16.0f, rcy - 16.0f + (float)i * 5.6f, 32.0f, 3.6f,
              blit ? 0.950f : 0.220f, blit ? 0.190f : 0.150f, blit ? 0.230f : 0.170f, 1.0f);
    }
  }

  // ---- the charge row: same amber well, frame, segment marks and LED as the full-size device
  const float prowh = 32.0f;
  float prowY = hy + hh + 6.0f, prowC = prowY + prowh * 0.5f;
  {
    float bt = clampf(battShown, 0.0f, 1.0f);
    bool dead = bt <= 0.001f;
    bool low = bt < 0.34f;
    float cr = low ? 0.900f : 1.000f, cg = low ? 0.230f : 0.580f, cb = low ? 0.170f : 0.120f;
    ui.textTracked(dx + 16.0f, prowC - 7.0f, "POWER", PXS(14.0f), 2.2f, 0.760f, 0.830f, 0.880f);
    float bh = clampf(11.0f * clampf(st.battScale, 0.60f, 2.00f), 7.0f, 22.0f);
    float wx = dx + 78.0f, ww = dw - 78.0f - 70.0f;
    float wy = prowC - bh * 0.5f - 3.0f, wh = bh + 6.0f;
    ui.quad(wx, wy, ww, wh, 0.008f, 0.012f, 0.014f, 0.96f);
    ui.quad(wx, wy, ww, 2.0f, 0.0f, 0.0f, 0.0f, 0.60f);
    ui.frame(wx, wy, ww, wh, 1.0f, 1.0f, 1.0f, 1.0f, 0.055f);
    float iw = (ww - 6.0f) * bt;
    ui.quad(wx + 3.0f, wy + 3.0f, iw, bh, cr, cg, cb, 1.0f);
    ui.quad(wx + 3.0f, wy + 3.0f, iw, 2.0f, 1.0f, 0.90f, 0.62f, 0.45f);
    for(int i = 1; i < 9; i++)
      ui.quad(wx + 3.0f + (float)i * ((ww - 6.0f) / 9.0f), wy + 3.0f, 1.6f, bh, 0.015f, 0.018f, 0.020f, 0.40f);
    char pb[16];
    snprintf(pb, sizeof pb, "%d%%", (int)(bt * 100.0f + 0.5f));
    ui.text(dx + dw - 26.0f - ui.textWidth(pb, PXS(19.0f)), prowC - 10.0f, pb, PXS(19.0f), 0.972f, 0.949f, 0.914f);
    ui.disc(dx + dw - 16.0f, prowC, 3.4f, cr, cg, cb, dead ? 0.25f : 0.85f);
    if(low) ui.textTracked(dx + 16.0f, prowC + 8.0f, dead ? "DEAD" : "LOW", PXS(12.0f), 1.4f, cr, cg, cb);
  }

  // ---- the maze, drawn as a wireframe: purple walls, a cyan corner tick here and there.
  // Co-op: the other player's device reveals the same 11 cells around him, so his patch is drawn too,
  // in amber. Nothing is revealed that one of the two players has not stood next to.
  const int R = 11;
  float mx0 = dx + 16.0f, my0 = prowY + prowh + 10.0f;
  float mw = dw - 32.0f, mh = dy + dh - 38.0f - my0;
  int pcx = (int)(pos.x / CELL), pcz = (int)(pos.z / CELL);
  int frx = 0, frz = 0;
  bool friendOn = false;
  if(!remotes.empty()){ frx = (int)(remotes[0].x / CELL); frz = (int)(remotes[0].z / CELL); friendOn = true; }
  // the window is the union of both devices' patches, never more than two patches wide: a friend
  // further away than that is an edge marker, not more map
  int ux0 = friendOn ? std::max(frx - R, pcx - 2 * R) : pcx - R;
  int ux1 = friendOn ? std::min(frx + R, pcx + 2 * R) : pcx + R;
  int uz0 = friendOn ? std::max(frz - R, pcz - 2 * R) : pcz - R;
  int uz1 = friendOn ? std::min(frz + R, pcz + 2 * R) : pcz + R;
  int x0 = std::min(pcx - R, ux0), x1 = std::max(pcx + R, ux1);
  int z0 = std::min(pcz - R, uz0), z1 = std::max(pcz + R, uz1);
  x0 = std::max(0, x0); z0 = std::max(0, z0);
  x1 = std::min(maze.W - 1, x1); z1 = std::min(maze.H - 1, z1);
  int winW = x1 - x0 + 1, winH = z1 - z0 + 1;
  float cs = std::min(mw / (float)winW, mh / (float)winH);
  float ox = mx0 + (mw - cs * (float)winW) * 0.5f;
  float oy = my0 + (mh - cs * (float)winH) * 0.5f;
  ui.quad(ox, oy, cs * (float)winW, cs * (float)winH, 0.018f, 0.012f, 0.034f, 0.92f);
  const float t = 5.2f;
  for(int z = z0; z <= z1; z++)
    for(int x = x0; x <= x1; x++){
      if(x < 0 || z < 0 || x >= maze.W || z >= maze.H) continue;
      bool mine = std::abs(x - pcx) <= R && std::abs(z - pcz) <= R;
      bool his = friendOn && std::abs(x - frx) <= R && std::abs(z - frz) <= R;
      if(!mine && !his) continue;
      float px = ox + (float)(x - x0) * cs, py = oy + (float)(z - z0) * cs;
      // his patch, where it is only his, is amber and dimmer: you can tell whose device saw it
      float er = mine ? 0.780f : 0.900f, eg = mine ? 0.330f : 0.560f, eb = mine ? 0.980f : 0.180f;
      if(maze.grid[maze.idx(x, z)] != 1){
        if(mine) ui.quad(px, py, cs, cs, 0.105f, 0.055f, 0.200f, 0.80f);        // open floor, violet glow
        else ui.quad(px, py, cs, cs, 0.150f, 0.090f, 0.030f, 0.70f);            // his floor, amber glow
        continue;
      }
      ui.quad(px, py, cs, cs, mine ? 0.028f : 0.045f, mine ? 0.020f : 0.030f, mine ? 0.070f : 0.020f, 0.90f);
      if(!maze.isWall(x, z - 1)) ui.quad(px, py, cs, t, er, eg, eb, 1.0f);
      if(!maze.isWall(x, z + 1)) ui.quad(px, py + cs - t, cs, t, er, eg, eb, 1.0f);
      if(!maze.isWall(x - 1, z)) ui.quad(px, py, t, cs, er, eg, eb, 1.0f);
      if(!maze.isWall(x + 1, z)) ui.quad(px + cs - t, py, t, cs, er, eg, eb, 1.0f);
      if(mine && ((x * 7 + z * 3) & 7) == 0)
        ui.quad(px + cs * 0.5f - 1.8f, py + cs * 0.5f - 1.8f, 3.6f, 3.6f, 0.400f, 0.950f, 1.0f, 0.85f);
    }
  // him: an amber arrow where his device puts him, and an edge marker when he is off this window
  if(friendOn){
    if(frx >= x0 && frx <= x1 && frz >= z0 && frz <= z1){
      float fxp = ox + (float)(frx - x0) * cs + cs * 0.5f, fyp = oy + (float)(frz - z0) * cs + cs * 0.5f;
      ui.discFade(fxp, fyp, cs * 1.4f, 1.0f, 0.85f, 0.55f, 0.34f, 16);
      float fyaw = remotes.empty() ? 0.0f : remotes[0].yaw;
      ui.tri(fxp, fyp, cs * 0.86f, -fyaw, 0.10f, 0.06f, 0.02f, 0.90f);
      ui.tri(fxp, fyp, cs * 0.62f, -fyaw, 1.00f, 0.72f, 0.30f, 1.0f);
    } else {
      float fxp = ox + (float)(frx - x0) * cs + cs * 0.5f, fyp = oy + (float)(frz - z0) * cs + cs * 0.5f;
      fxp = clampf(fxp, ox + 5.0f, ox + cs * (float)winW - 5.0f);
      fyp = clampf(fyp, oy + 5.0f, oy + cs * (float)winH - 5.0f);
      ui.disc(fxp, fyp, 4.0f, 1.0f, 0.72f, 0.30f, 0.95f, 12);
      char fb[16]; snprintf(fb, sizeof fb, "%dm", (int)(std::sqrt((remotes[0].x - pos.x) * (remotes[0].x - pos.x) + (remotes[0].z - pos.z) * (remotes[0].z - pos.z))));
      ui.text(fxp + 7.0f, fyp - 5.0f, fb, PXS(11.0f), 1.0f, 0.78f, 0.40f);
    }
  }
  // you: a white arrow pointing the way you are looking, with a soft glow behind it
  float ccx = ox + (float)(pcx - x0) * cs + cs * 0.5f, ccy = oy + (float)(pcz - z0) * cs + cs * 0.5f;
  ui.discFade(ccx, ccy, cs * 1.6f, 1.0f, 1.0f, 1.0f, 0.42f, 18);
  ui.tri(ccx, ccy, cs * 0.92f, -yaw, 0.030f, 0.020f, 0.060f, 0.90f);   // a dark edge so it reads
  ui.tri(ccx, ccy, cs * 0.70f, -yaw, 1.0f, 1.0f, 1.0f, 1.0f);
  // keys: a pale dot when in range, nothing when it is not - the device has no arrows
  for(auto& k : keys){
    if(k.taken) continue;
    int kx = (int)(k.x / CELL), kz = (int)(k.z / CELL);
    if(std::abs(kx - pcx) <= R && std::abs(kz - pcz) <= R){
      float px = ox + (float)(kx - x0) * cs + cs * 0.5f;
      float py = oy + (float)(kz - z0) * cs + cs * 0.5f;
      ui.disc(px, py, std::max(1.8f, cs * 0.28f), 1.0f, 0.900f, 0.150f, 1.0f, 12);   // keys: yellow
    }
    // keys out of range show nothing on the edge: there are no arrows on the device
  }
  // hunters on the easy difficulties, exactly as before, in red
  if(diffSel >= 1 && diffSel <= 3){
    for(auto& mn : monsters){
      int hx2 = (int)(mn.x / CELL), hz2 = (int)(mn.z / CELL);
      if(std::abs(hx2 - pcx) <= R && std::abs(hz2 - pcz) <= R){
        float px = ox + (float)(hx2 - x0) * cs + cs * 0.5f;
        float py = oy + (float)(hz2 - z0) * cs + cs * 0.5f;
        float r0 = std::max(2.6f, cs * 0.42f);
        ui.disc(px, py, r0, 1.0f, 0.140f, 0.170f, 1.0f, 14);   // hunters: red dot, not an arrow
      }
    }
  }
  // the way out: a green square when in range, nothing when it is not
  {
    int ex = maze.exitX, ez = maze.exitZ;
    if(std::abs(ex - pcx) <= R && std::abs(ez - pcz) <= R){
      float px = ox + (float)(ex - x0) * cs + cs * 0.5f;
      float py = oy + (float)(ez - z0) * cs + cs * 0.5f;
      ui.quad(px - cs * 0.38f, py - cs * 0.38f, cs * 0.76f, cs * 0.76f, 0.250f, 0.950f, 0.330f, 1.0f);  // exit: green
    }
    // out of range the exit shows nothing: no arrows on the device
  }
  // ---- footer
  char fb[96], kbd[32];
  snprintf(fb, sizeof fb, "KEYS %d/%d   -   %s - PUT IT AWAY", keysTaken, keysNeeded,
           Settings::keyName(st.keys[A_DEVICE], kbd, sizeof kbd));
  ui.textTrackedCentered(dx + dw * 0.5f, dy + dh - 34.0f, fb, PXS(12.0f), 1.5f, 0.520f, 0.760f, 0.840f);
}

void Game::statChip(float x, float y, float w, const char* val, const char* lab){
  // .statChip: 104 min width, dark fill, thin border, big value over a tiny label
  ui.quad(x, y, w, 44, 0.047f, 0.071f, 0.090f, 0.75f);
  ui.frame(x, y, w, 44, 1.0f, 0.106f, 0.153f, 0.192f, 1.0f);
  ui.textCentered(x + w * 0.5f, y + 8, val, PXS(15.0f), 0.910f, 0.933f, 0.953f);
  ui.textTrackedCentered(x + w * 0.5f, y + 28, lab, PXS(8.5f), 1.6f, 0.427f, 0.482f, 0.525f);
}

// A touch screen has no mouse: a tap and a look-drag used to raise a left click, and any action bound
// to a mouse button fired from that click. On the phone an action now comes from its own control and
// from nothing else. A physical keyboard still works, because a key binding is a real key.
bool Game::aDown(int a){
#ifdef MAZE_GLES2
  if(a >= 0 && a < 32 && p->in.actDown[a]) return true;
  if(st.keys[a] < 0) return false;                 // a mouse binding is not an action on the phone
#endif
  return st.down(p->in.down, p->in.mouse, a);
}
bool Game::aPressed(int a){
#ifdef MAZE_GLES2
  if(a >= 0 && a < 32 && p->in.actPressed[a]) return true;
  if(st.keys[a] < 0) return false;
#endif
  return st.pressed(p->in.pressed, p->in.mousePressed, a);
}

bool Game::btn3(float cx, float y, float w, const char* label, const char* sub, int kind, bool hot, float hOverride){
#ifdef MAZE_GLES2
  // ---- phone buttons: a rounded slab with a lit edge and a real pressed state, sized for a thumb,
  // instead of the flat outlined box the desktop keeps. Same palette and tracking as the rest of the
  // game, so a phone screen still reads as MAZEBOUND and not as a different app.
  float h = (hOverride > 0.0f) ? hOverride : ((kind == 2) ? MENU_BTN_H - 8.0f : MENU_BTN_H);
  bool hov = hot || hit(cx - w * 0.5f, y, w, h);
  bool pressed = hov && p->in.mouse[0];
  float hv = animStep(1000 + (int)(((size_t)label >> 3) % 200), hov, 14.0f);
  float lift = hv * 1.0f - (pressed ? 3.0f : 0.0f);
  float x = cx - w * 0.5f, yy = y - lift;
  bool click = clickNow && hit(cx - w * 0.5f, y, w, h);
  float rad = std::min(14.0f, h * 0.32f);
  auto rrect = [&](float rx, float ry, float rw, float rh, float rr, float r2, float g2, float b2, float a2){
    float rr2 = std::min(rr, std::min(rw, rh) * 0.5f);
    ui.quad(rx + rr2, ry, rw - 2.0f * rr2, rh, r2, g2, b2, a2);
    ui.quad(rx, ry + rr2, rr2, rh - 2.0f * rr2, r2, g2, b2, a2);
    ui.quad(rx + rw - rr2, ry + rr2, rr2, rh - 2.0f * rr2, r2, g2, b2, a2);
    ui.disc(rx + rr2, ry + rr2, rr2, r2, g2, b2, a2, 10);
    ui.disc(rx + rw - rr2, ry + rr2, rr2, r2, g2, b2, a2, 10);
    ui.disc(rx + rr2, ry + rh - rr2, rr2, r2, g2, b2, a2, 10);
    ui.disc(rx + rw - rr2, ry + rh - rr2, rr2, r2, g2, b2, a2, 10);
  };
  float pr = pressed ? 0.80f : 1.0f;
  // the slab is drawn 3 px inside its row, so a stack of rows that touch in the layout still reads as
  // separate pills on a phone. The touch target does not shrink: hit() still uses the whole row.
  float vy = yy + 3.0f, vh = h - 6.0f;
  float radv = std::min(rad, vh * 0.5f);
  // a soft halo under the row: warm for the primary action, cool for everything else
  float gr = (kind == 1) ? AMB_R : 0.30f, gg = (kind == 1) ? AMB_G : 0.72f, gb = (kind == 1) ? AMB_B : 0.84f;
  for(int k = 6; k >= 1; k--)
    rrect(x - (float)k, vy - (float)k + 2.0f, w + 2.0f * k, vh + 2.0f * k, radv + (float)k, gr, gg, gb,
          0.020f * (float)k * (0.35f + 0.65f * hv) * (kind == 2 ? 0.5f : 1.0f));
  // the slab: a border ring, then the fill inset inside it
  float br2 = (kind == 1) ? 0.78f : (kind == 2 ? 0.16f : 0.34f + 0.30f * hv);
  float bg2 = (kind == 1) ? 0.62f : (kind == 2 ? 0.19f : 0.52f + 0.32f * hv);
  float bb2 = (kind == 1) ? 0.24f : (kind == 2 ? 0.22f : 0.58f + 0.32f * hv);
  rrect(x, vy, w, vh, radv, br2, bg2, bb2, 0.95f);
  float fx = x + 2.0f, fy = vy + 2.0f, fw = w - 4.0f, fh = vh - 4.0f;
  if(kind == 1){
    rrect(fx, fy, fw, fh, rad - 2.0f, 0.235f * pr, 0.155f * pr, 0.055f * pr, 1.0f);
    rrect(fx, fy, fw, fh * 0.55f, rad - 2.0f, 0.330f * pr, 0.225f * pr, 0.090f * pr, 0.55f);
  } else if(kind == 2){
    rrect(fx, fy, fw, fh, rad - 2.0f, 0.042f * pr, 0.054f * pr, 0.066f * pr, 0.98f);
  } else {
    rrect(fx, fy, fw, fh, rad - 2.0f, 0.052f * pr, 0.076f * pr, 0.096f * pr, 1.0f);
    rrect(fx, fy, fw, fh * 0.55f, rad - 2.0f, 0.085f * pr, 0.115f * pr, 0.140f * pr, 0.45f);
    // a lit strip down the left edge, the same cyan the menus already use
    rrect(fx + 1.0f, fy + 3.0f, 4.0f, fh - 6.0f, 2.0f, 0.44f, 0.93f, 1.0f, 0.55f + 0.45f * hv);
  }
  // a bright line along the top edge, so the slab reads as lit from above
  ui.quad(fx + rad, fy + 0.5f, fw - 2.0f * rad, 1.0f, 1.0f, 1.0f, 1.0f, (kind == 1) ? 0.30f : 0.10f + 0.10f * hv);
  float tr = (kind == 1) ? 1.00f : (kind == 2 ? 0.52f + 0.40f * hv : 0.82f + 0.18f * hv);
  float tg = (kind == 1) ? 0.97f : (kind == 2 ? 0.60f + 0.35f * hv : 0.90f + 0.10f * hv);
  float tb = (kind == 1) ? 0.92f : (kind == 2 ? 0.66f + 0.30f * hv : 0.96f + 0.04f * hv);
  float ls = (kind == 2) ? PXS(12.0f) : PXS(13.5f);
  float track = (kind == 2) ? 2.6f : 3.4f;
  if(sub && *sub){
    ui.textTrackedCentered(cx, vy + vh * 0.5f - 19.0f, label, ls, track, tr, tg, tb);
    ui.textTrackedCentered(cx, vy + vh * 0.5f + 6.0f, sub, PXS(9.5f), 1.6f, 0.52f, 0.58f, 0.63f);
  } else {
    ui.textTrackedCentered(cx, vy + vh * 0.5f - 7.0f, label, ls, track, tr, tg, tb);
  }
  return click;
#else
  float h = (hOverride > 0.0f) ? hOverride : ((kind == 2) ? 38.0f : 46.0f);
  bool hov = hot || hit(cx - w * 0.5f, y, w, h);
  bool pressed = hov && p->in.mouse[0];
  // .btn transition: transform .16s, color .16s, border-color .16s, box-shadow .2s
  float hv = animStep(1000 + (int)(((size_t)label >> 3) % 200), hov, 14.0f);
  float lift = hv * 1.0f - (pressed ? 2.0f : 0.0f);
  float x = cx - w * 0.5f, yy = y - lift;
  bool click = clickNow && hit(cx - w * 0.5f, y, w, h);
  if(kind == 1){        // .btn.primary
    vgrad(ui, x, yy, w, h, 0.361f, 0.235f, 0.071f, 0.086f, 0.059f, 0.031f, 0.96f, 10);
  } else if(kind == 2){ // .btn.ghost
    ui.quad(x, yy, w, h, 0.035f, 0.047f, 0.059f, 0.85f);
  } else {              // .btn
    vgrad(ui, x, yy, w, h, 0.075f, 0.106f, 0.133f, 0.027f, 0.043f, 0.059f, 0.95f, 10);
  }
  if(hv > 0.01f){
    for(int k = 5; k >= 1; k--) ui.frame(x - (float)k, yy - (float)k, w + 2.0f * k, h + 2.0f * k, 1.0f, AMB_R, AMB_G, AMB_B, 0.042f * (float)k * hv);
    // .btn::before: one .45 s sweep across the button each time the pointer arrives
    if(hov && shineId != label){ shineId = label; shineStart = uiTime; }
    float sp = (shinePhaseOverride >= 0.0f) ? shinePhaseOverride : (uiTime - shineStart) / 0.45f;
    if(sp >= 0.0f && sp < 1.0f){
      float e = sp * sp * (3.0f - 2.0f * sp);          // ease
      float bx = x - w * 0.35f + e * w * 1.7f;
      for(int i = 0; i < 12; i++){
        float u = (float)i / 11.0f, a = (1.0f - std::fabs(u - 0.5f) * 2.0f) * 0.11f;
        float qx = bx + u * w * 0.20f, qw = w * 0.021f;
        if(qx < x){ qw -= (x - qx); qx = x; }
        if(qx + qw > x + w) qw = x + w - qx;
        if(qw > 0.0f) ui.quad(qx, yy, qw, h, 1.0f, 1.0f, 1.0f, a);
      }
    }
  } else if(shineId == label) shineId = nullptr;
  float br = (kind == 1) ? (0.788f + 0.192f * hv) : (kind == 2 ? (0.106f + (AMB_R - 0.106f) * hv) : (BOR_R + (AMB_R - BOR_R) * hv));
  float bg = (kind == 1) ? (0.541f + 0.179f * hv) : (kind == 2 ? (0.153f + (AMB_G - 0.153f) * hv) : (BOR_G + (AMB_G - BOR_G) * hv));
  float bb = (kind == 1) ? (0.180f + 0.120f * hv) : (kind == 2 ? (0.192f + (AMB_B - 0.192f) * hv) : (BOR_B + (AMB_B - BOR_B) * hv));
  ui.frame(x, yy, w, h, 1.0f, br, bg, bb, 1.0f);
  float tr = (kind == 1) ? (0.976f + 0.024f * hv) : (kind == 2 ? (0.541f + 0.459f * hv) : (0.761f + 0.239f * hv));
  float tg = (kind == 1) ? (0.910f + 0.059f * hv) : (kind == 2 ? (0.592f + 0.408f * hv) : (0.808f + 0.192f * hv));
  float tb = (kind == 1) ? (0.831f + 0.087f * hv) : (kind == 2 ? (0.635f + 0.365f * hv) : (0.847f + 0.153f * hv));
  float ls = (kind == 2) ? PXS(11.0f) : PXS(12.5f);
  float track = (kind == 2) ? 2.6f : 3.4f;
  if(sub && *sub){
    ui.textTrackedCentered(cx, yy + h * 0.5f - 16.0f, label, ls, track, tr, tg, tb);
    ui.textTrackedCentered(cx, yy + h * 0.5f + 4.0f, sub, PXS(9.0f), 1.6f, 0.459f, 0.510f, 0.553f);
  } else {
    ui.textTrackedCentered(cx, yy + h * 0.5f - 5.0f, label, ls, track, tr, tg, tb);
  }
  return click;
#endif
}

void Game::meterBar(float x, float y, float w, float h, float t, float r, float g, float b){
  ui.quad(x, y, w, h, 0, 0, 0, 0.75f);
  ui.frame(x, y, w, h, 1.0f, 0.227f, 0.196f, 0.227f, 1.0f);
  t = clampf(t, 0.0f, 1.0f);
  ui.quad(x + 1, y + 1, (w - 2) * t, h - 2, r, g, b, 1.0f);
}

void Game::togglePill(float x, float y, bool on){
  // .tog: 64 px wide text pill, amber when on, colour transition .15s
  float v = animStep(1600 + (int)((x * 0.37f + y * 1.7f)) % 240, on, 20.0f);
  ui.quad(x, y, 64, 24, 0.353f * v, 0.216f * v, 0.078f * v, 0.45f + 0.55f * v);
  ui.frame(x, y, 64, 24, 1.0f, 0.239f + (0.541f - 0.239f) * v, 0.208f + (0.353f - 0.208f) * v, 0.239f + (0.149f - 0.239f) * v, 1.0f);
  ui.textTrackedCentered(x + 32, y + 7, on ? "ON" : "OFF", PXS(10.0f), 1.4f,
                        0.482f + (1.0f - 0.482f) * v, 0.447f + (0.851f - 0.447f) * v, 0.412f + (0.627f - 0.412f) * v);
}

#ifdef MAZE_GLES2
// The phone has no keyboard: every action is done by a control on the glass, so the CONTROLS screens
// name that control instead of a key. Nothing here is rebindable on a touch screen.
static const char* touchControlName(int a){
  switch(a){
    case A_FWD: case A_BACK: case A_LEFT: case A_RIGHT: return "STICK";
    case A_RUN:      return "RUN BTN";
    case A_CROUCH:   return "CRCH BTN";
    case A_JUMP:     return "JUMP BTN";
    case A_INTERACT: return "USE BTN";
    case A_FLASH:    return "LIGHT BTN";
    case A_THROW:    return "THROW BTN";
    case A_PEEK_L:   return "PEEK BTN";
    case A_PEEK_R:   return "PEEK BTN";
    case A_PAUSE:    return "PAUSE BTN";
    case A_ZOOM:     return "ZOOM BTN";
    case A_DEVICE:   return "MAP BTN";
    case A_SLOT1:    return "PACK 1";
    case A_SLOT2:    return "PACK 2";
    case A_SLOT3:    return "PACK 3";
    case A_SLOT4:    return "PACK 4";
    default:         return "-";
  }
}
#endif

void Game::keyCell(float x, float y, float w, const char* txt, bool listening){
  // .keyCell, with the .listen pulse from the browser build
  ui.quad(x, y, w, 26, 0, 0, 0, 0.35f);
  if(listening){
    float ph = 0.5f + 0.5f * std::sin(uiTime * 3.927f);      // .8 s alternate -> 1.6 s period
    for(int k = 3; k >= 1; k--) ui.frame(x - (float)k, y - (float)k, w + 2.0f * k, 26 + 2.0f * k, 1.0f, 0.753f, 0.224f, 0.169f, (0.02f + 0.14f * ph) * (float)k);
  }
  ui.frame(x, y, w, 26, 1.0f, listening ? 0.753f : 0.239f, listening ? 0.224f : 0.208f, listening ? 0.169f : 0.239f, 1.0f);
  ui.textTrackedCentered(x + w * 0.5f, y + 8, txt, PXS(10.5f), 1.2f, listening ? 1.0f : 0.812f, listening ? 0.816f : 0.769f, listening ? 0.784f : 0.722f);
}

void Game::segBox(float x, float y, const char* a, const char* b, bool secondOn){
  // .seg: two cells, the active one amber
  float w1 = 62, w2 = 62;
  ui.frame(x, y, w1 + w2, 24, 1.0f, 0.239f, 0.208f, 0.239f, 1.0f);
  ui.quad(x + 1, y + 1, w1 - 1, 22, 0.353f, 0.216f, 0.078f, secondOn ? 0.0f : 1.0f);
  ui.quad(x + w1, y + 1, w2 - 1, 22, 0.353f, 0.216f, 0.078f, secondOn ? 1.0f : 0.0f);
  ui.quad(x + w1, y, 1, 24, 0.180f, 0.157f, 0.180f, 1.0f);
  ui.textTrackedCentered(x + w1 * 0.5f, y + 6, a, PXS(10.0f), 1.2f, secondOn ? 0.482f : 1.0f, secondOn ? 0.447f : 0.851f, secondOn ? 0.412f : 0.627f);
  ui.textTrackedCentered(x + w1 + w2 * 0.5f, y + 6, b, PXS(10.0f), 1.2f, secondOn ? 1.0f : 0.482f, secondOn ? 0.851f : 0.447f, secondOn ? 0.627f : 0.412f);
}

void Game::endTitle(float cx, float y, const char* txt, bool green){
  // .bigRed / .winGreen
  float r = green ? 0.290f : 0.702f, g = green ? 0.647f : 0.125f, b = green ? 0.392f : 0.125f;
  for(int k = 6; k >= 1; k--) ui.textTrackedCentered(cx, y, txt, PXS(60.0f), 8.0f, r, g, b, 0.035f * (float)k);
  ui.textTrackedCentered(cx, y, txt, PXS(60.0f), 8.0f, green ? 0.545f : 0.878f, green ? 0.851f : 0.298f, green ? 0.604f : 0.271f);
}

void Game::screenBg(float W, float H, float dim){
  // .screen: radial-gradient(120% 85% at 50% -12%, #0e1c26, #070c11 46%, #020406)
  const int BANDS = 48;
  for(int i = 0; i < BANDS; i++){
    float t = (float)i / (float)(BANDS - 1), r, g, b;
    if(t < 0.46f){ float u = t / 0.46f; r = 0.055f + (0.027f - 0.055f) * u; g = 0.110f + (0.047f - 0.110f) * u; b = 0.149f + (0.067f - 0.149f) * u; }
    else { float u = (t - 0.46f) / 0.54f; r = 0.027f + (0.008f - 0.027f) * u; g = 0.047f + (0.016f - 0.047f) * u; b = 0.067f + (0.024f - 0.067f) * u; }
    ui.quad(0, (float)H * t - 1.0f, (float)W, (float)H / (float)(BANDS - 1) + 2.0f, r, g, b, dim);
  }
  // .screen::before: two soft glows that drift, 22 s alternate
  float dx = std::sin(uiTime * 0.29f) * (float)W * 0.028f, dy = std::cos(uiTime * 0.23f) * (float)H * 0.020f;
  glow((float)W * 0.20f + dx, (float)H * 0.16f + dy, (float)W * 0.52f, AMB_R, AMB_G, AMB_B, 0.10f * dim);
  glow((float)W * 0.80f - dx, (float)H * 0.76f - dy, (float)W * 0.55f, 0.149f, 0.471f, 0.588f, 0.16f * dim);
  // .screen::after: 1px scanline every 4px at .03 alpha
  for(float y = 0; y < (float)H; y += 4.0f) ui.quad(0, y, (float)W, 1.0f, 1.0f, 1.0f, 1.0f, 0.010f * dim);
}

void Game::titleBlock(float cx, float y, const char* title, const char* sub){
  // .title: letter-spacing .2em, white-to-grey gradient, amber glow
  float sc = PXS(78.0f), track = 78.0f * 0.2f;
  float tw = ui.trackedWidth(title, sc, track), tx = cx - tw * 0.5f;
  for(int k = 7; k >= 1; k--) ui.textTracked(tx, y, title, sc, track, AMB_R, AMB_G, AMB_B, 0.028f * (float)k);
  ui.textTracked(tx, y, title, sc, track, 0.957f, 0.969f, 0.976f);
  ui.textTracked(tx + 1.6f, y, title, sc, track, 0.875f, 0.906f, 0.925f, 0.80f);
  // the lower third of the css gradient, hinted with a darker pass
  ui.textTracked(tx, y + 3.0f, title, sc, track, 0.463f, 0.518f, 0.561f, 0.22f);
  ui.textTrackedCentered(cx, y + 100.0f, sub, PXS(11.0f), 4.4f, 0.427f, 0.482f, 0.525f);
  // .rule: a 190 px amber fade with a diamond in the middle
  float ry = y + 132.0f;
  for(int i = 0; i < 76; i++){
    float t = (float)i / 75.0f, a = 1.0f - std::fabs(t - 0.5f) * 2.0f;
    ui.quad(cx - 95.0f + (float)i * 2.5f, ry, 2.7f, 1.0f, 0.02f + AMB_R * a, 0.02f + AMB_G * a, 0.02f + AMB_B * a, 1.0f);
  }
  ui.diamond(cx, ry, AMB_R, AMB_G, AMB_B, 1.0f, 3.2f);
}

bool Game::menuButton(float cx, float cy, float w, float h, const char* label, const char* sub, int kind, bool forceHot){
  (void)h;
  float w2 = (kind == 2) ? std::min(w, 230.0f) : w;
  return btn3(cx, cy, w2, label, sub, kind, forceHot);
}

void Game::applySlider(int tab, int row, float t){
  t = clampf(t, 0.0f, 1.0f);
  if(tab == 0){
    if(row == 1) pend.scale = 0.40f + t * 0.60f;
    else if(row == 2) pend.uiScale = 0.75f + t * 0.75f;
    else if(row == 3) pend.fogFar = 16.0f + t * 44.0f;
    else if(row == 4) pend.fov = 60.0f + t * 40.0f;
    else if(row == 5) pend.brightness = 0.50f + t * 1.30f;
  } else if(tab == 1){
    int v = (int)(t * 100.0f + 0.5f);
    if(row == 0) pend.volume = v; else if(row == 1) pend.sfxVol = v; else if(row == 2) pend.monVol = v;
  } else if(tab == 3 && row == 2){
    pend.devScale = 0.70f + t * 0.90f;
  } else if(tab == 2 && row == A_COUNT){
    pend.sens = 20.0f + t * 180.0f;
  } else if(tab == 4 && row < Settings::FX_COUNT){
    pend.fxAmt[row] = 0.02f + t * 0.98f;
    if(pend.fxAmt[row] > 0.02f) pend.fxOn[row] = 1;
    }
}

void Game::drawHud(){
  if(g_itemCard >= 0) return;   // capture only: no HUD over the item card
  glDisable(GL_CULL_FACE);          // the HUD is flat quads
  if(state != 6) settingsInit = false;
  // the GUI is laid out on a virtual canvas and scaled at upload, so one setting resizes the HUD,
  // the menus and the text together. The 3D scene always renders at the real window size.
  int RW = p->width, RH = p->height;
  float uis = uiScaleNow();
  float W = (float)RW / uis, H = (float)RH / uis;
  ui.setScale(uis);
  ui.totalVerts = 0;
  mouseX = (float)p->in.mx / uis; mouseY = (float)p->in.my / uis; clickNow = p->in.mousePressed[0];
  if(p->in.packToggle){ p->in.packToggle = false; showPack = !showPack; }
  float udt = clampf((float)p->dt, 0.0f, 0.1f);
  if(!uiTimeFreeze) uiTime += udt;
  if(loadT > 0.0f) loadT -= udt; else if(fadeT > 0.0f) fadeT -= udt;   // #fader: opacity 1.1s
  // css screen slide: slideOutUp/Down .42 s, then slideInUp/Down .48 s, both 105% and fading
  float slideY = 0.0f, slideA = 1.0f;
  if(transTo >= 0){
    const float OUT = 0.42f, IN = 0.48f;
    if(!transFreeze) transT += udt;
    if(transT < OUT){
      float k = transT / OUT; k = k * k * (3.0f - 2.0f * k);
      slideY = (transUp ? -1.0f : 1.0f) * H * 1.05f * k;
      slideA = 1.0f - k;
    } else if(transT < OUT + IN){
      if(state != transTo){ state = transTo; transFrom = -1; }
      float k = (transT - OUT) / IN; k = 1.0f - (1.0f - k) * (1.0f - k);
      slideY = (transUp ? 1.0f : -1.0f) * H * 1.05f * (1.0f - k);
      slideA = k;
    } else {
      state = transTo; transTo = -1; slideY = 0.0f; slideA = 1.0f;
    }
  }
  ui.offX = 0.0f; ui.offY = slideY; ui.mulA = slideA;
  drawScreenState(W, H);

  if(state == 1){
    // the search prompt and its progress, right under the crosshair
    if(searchIdx >= 0){
      float pr = clampf(searchT / 1.2f, 0.0f, 1.0f);
      float bw = 96.0f, by = H * 0.5f + 34.0f, bx = W * 0.5f - bw * 0.5f;
      ui.quad(bx, by, bw, 6.0f, 0.08f, 0.10f, 0.12f, 0.85f);
      ui.quad(bx, by, bw * pr, 6.0f, 1.00f, 0.78f, 0.34f, 1.0f);
      ui.textTrackedCentered(W * 0.5f, by + 14.0f, "SEARCHING", PXS(9.0f), 1.4f, 0.92f, 0.92f, 0.92f);
    } else if(lookItem >= 0){
#ifdef MAZE_GLES2
      // the phone has a USE button and no mouse, so the prompt names the control that works
      ui.textTrackedCentered(W * 0.5f, H * 0.5f + 34.0f, "USE   SEARCH", PXS(10.0f), 1.5f, 0.96f, 0.93f, 0.82f);
#else
      ui.textTrackedCentered(W * 0.5f, H * 0.5f + 34.0f, "LEFT CLICK   SEARCH", PXS(10.0f), 1.5f, 0.96f, 0.93f, 0.82f);
#endif
    }
  }
  if(state == 1 && flashT > 0.0f){
    // the bloom, the rays and the exposure blowout are done in the FX pass on the real frame.
    // What is left here is only the violet afterglow that stays in the eye a moment longer.
    float fi = ultraFlashEnv();
    ui.quad(0.0f, 0.0f, W, H, 0.60f, 0.34f, 1.0f, 0.42f * fi);
    ui.quad(0.0f, 0.0f, W, H, 0.92f, 0.84f, 1.0f, 0.22f * fi);
  }
  ui.offX = 0.0f; ui.offY = 0.0f; ui.mulA = 1.0f;
  drawBootLayers(W, H);
#ifdef MAZE_GLES2
  // on the glass, above the effect pass, so a finger can see what it is about to press
  if(state == 1 && loadT <= 0.0f){
    // the platform hit-tests in real pixels, so the controls are drawn in real pixels too: at any GUI
    // scale a button is exactly where a finger finds it
    ui.setScale(1.0f);
    drawTouchControls((float)p->width, (float)p->height, uis);
    ui.setScale(uis);
  }
#endif
  ui.flush(p->width, p->height);
}

void Game::drawItemParts(const std::vector<ItemPart>& parts, const Mat4& base, float scale, const float col[3], float bright){
  GLint uCol = glGetUniformLocation(propProg, "uTintCol");
  GLint uMod = glGetUniformLocation(propProg, "uModel");
  GLint uTn = glGetUniformLocation(propProg, "uTint");
  for(const auto& part : parts){
    if(!part.m.ok) continue;
    glUniform1f(uTn, bright);
    glUniform3f(uCol, col[0] * part.shade, col[1] * part.shade, col[2] * part.shade);
    glUniformMatrix4fv(uMod, 1, GL_FALSE, (base * matS(scale)).m);
    glBindVertexArray(part.m.vao);
    glDrawArrays(GL_TRIANGLES, 0, part.m.count);
  }
  glUniform1f(uTn, 1.0f);
  glUniform3f(uCol, 1.0f, 1.0f, 1.0f);
}

void Game::useUltraFlash(){
  flashT = flashDur;
  audio.flashBurst();
  int hit = 0;
  for(auto& mn : monsters){
    float mdx = mn.x - pos.x, mdz = mn.z - pos.z;
    if(mdx * mdx + mdz * mdz < 18.0f * 18.0f){
      mn.blindT = 5.0f;              // five seconds: blind, standing still, and it cannot catch you
      mn.state = 3; mn.unseenT = 0.0f; mn.searchT = 0.0f;
      mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1; mn.listenT = 0.0f; mn.pauseT = 0.0f;
      hit++;
    }
  }
  fprintf(stderr, "flash: %d hunter(s) blinded for 5 s\n", hit);
  toast(hit ? "ULTRA FLASH: BLINDED 5 SECONDS" : "ULTRA FLASH");
}

float Game::ultraFlashEnv() const {
  if(flashT <= 0.0f) return 0.0f;
  float t = flashDur - flashT;
  if(t < 0.0f) t = 0.0f;
  return (t < 0.05f) ? (t / 0.05f) : std::exp(-(t - 0.05f) * 2.6f);
}

void Game::beginIntro(){
  intro.setAudio(&audio);
  if(!intro.open(g_assetRoot + "assets/")){
    fprintf(stderr, "cutscene: %s - going straight into the maze\n", intro.why.c_str());
    startRun(true);
    return;
  }
  fprintf(stderr, "cutscene: %d frames, %dx%d, %.0f fps, %.3f s, audio %s\n",
          intro.frameCount, intro.fw, intro.fh, intro.fps, intro.length(), intro.audioPath.c_str());
  intro.start();
  state = 12;
}

void Game::updateCutscene(float dt){
  intro.update(dt);
  if(!intro.finished()) return;
  fprintf(stderr, "cutscene: %s after %.2f s, %d frames shown, decode avg %.1f ms max %.1f ms, starved %d\n",
          intro.skipped ? "skipped" : "played to the end", intro.clockNow(), intro.shown,
          intro.decodeAvg(), intro.decodeMsMax, intro.starved);
  intro.close();
  startRun(true);                 // the same spawn ENTER MAZEBOUND always used
}

void Game::drawCutscene(float W, float H){
  intro.draw((int)W, (int)H);
}

void Game::drawScreenState(float W, float H){
  // capture only: the item card shows the model on its own, so no HUD and no overlays
  if(g_itemCard >= 0) return;
  char buf[160];
  if(state == 23){
#ifdef MAZE_GLES2
    drawLayoutEditor();
#endif
  } else if(state == 12){
    drawCutscene(W, H);
  } else if(state == 20 || state == 21 || state == 22){
    drawOnline(W, H);
  } else if(state == 0){
    screenBg(W, H, 1.0f);
    titleBlock(W * 0.5f, H * 0.085f, "MAZEBOUND", "FIND THE KEYS - OPEN THE DOOR - DO NOT BE CAUGHT");
    const int menuCount = 4;
    const char* items[4] = { "PLAY", "ONLINE", "SETTINGS", "QUIT" };
    const char* subs[4] = { "PICK A MODE", "HOST OR JOIN OVER THE INTERNET", "", "" };
    float by = std::max(H * 0.30f, (H - (float)menuCount * TITLE_PITCH) * 0.5f);
#ifndef MAZE_GLES2
    bool menuHidden = updPanel;
#else
    bool menuHidden = false;
#endif
    for(int i = 0; i < menuCount && !menuHidden; i++){
      int kind = (i == 0) ? 1 : (i == menuCount - 1 ? 2 : 0);
      float w2 = (kind == 2) ? 230.0f : 330.0f;
      float y = by + (float)i * TITLE_PITCH;
      bool hov = hit(W * 0.5f - w2 * 0.5f, y, w2, MENU_BTN_H);
      if(hov) menuSel = i;
      if(btn3(W * 0.5f, y, w2, items[i], subs[i], kind, menuSel == i && !hov, MENU_BTN_H)){
        mazeGameLog("ui: main menu item %d (%s) pressed", i, items[i]);
        if(i == 0){
          modeSel = 0;
          st.setupDone = true;      // no first-run setup any more: PLAY goes straight to the mode screen
          goScreen(9, true);
        }
        else if(i == 1){ onlineSel = 0; onlineMsg.clear(); goScreen(20, true); }
        else if(i == 2){ setTab = 0; setRow = 0; rebindAction = -1; settingsReturn = 0; goScreen(6, true); }
        else p->requestClose();
      }
    }
#ifndef MAZE_GLES2
    {
      // both bottom-right lines keep a clear margin from the frame edge and can never
      // run past it: textTrackedFit shrinks, then elides, if a line would not fit
      const float RM = 48.0f;            // right margin, in canvas px
      const float LM = 12.0f;            // the left edge it may never cross
      char vl[64];
      snprintf(vl, sizeof vl, "MAZEBOUND  v%s %s", upd::version(), upd::build());
      const float vsc = PXS(9.5f), vtr = 1.6f;
      float vw = ui.trackedWidth(vl, vsc, vtr);
      float vx = W - RM - vw;
      if(vx < LM) vx = LM;
      ui.textTrackedFit(vx, H - 26, vl, vsc, vtr, W - RM - vx, 0.239f, 0.286f, 0.322f);
      if(upd::available()){
        // one quiet amber line, nothing that interrupts him
        upd::State us = upd::state();
        char ul[96];
        if(us.phase == upd::PH_READY) snprintf(ul, sizeof ul, "UPDATE v%s %s IS DOWNLOADED - U", us.version.c_str(), us.build.c_str());
        else snprintf(ul, sizeof ul, "UPDATE v%s %s IS READY - U", us.version.c_str(), us.build.c_str());
        const float usc = PXS(10.0f), utr = 1.6f;
        float tw = ui.trackedWidth(ul, usc, utr);
        float ux = W - RM - tw;
        if(ux < LM) ux = LM;
        float drawn = ui.textTrackedFit(ux, H - 46, ul, usc, utr, W - RM - ux, AMB_R, AMB_G, AMB_B, 0.95f);
        if(hit(ux - 4, H - 50, drawn + 8, 18) && clickNow) updPanel = true;
      }
    }
#else
    ui.textTracked(W - 186, H - 26, "MAZEBOUND  v3.19.52", PXS(9.5f), 1.6f, 0.239f, 0.286f, 0.322f);
#endif
#ifndef MAZE_GLES2
    if(updPanel) drawUpdatePanel(W, H);
#endif
  } else if(state == 9){
    screenBg(W, H, 1.0f);
    ui.textTrackedCentered(W * 0.5f, 54.0f, "SELECT MODE", PXS(10.0f), 4.6f, 0.435f, 0.490f, 0.533f);
    float cw = 296, ch = 216, gap = 22;
    float x0 = (W - (2 * cw + gap)) * 0.5f, cy = (H - ch) * 0.5f - 24.0f;
    for(int i = 0; i < 2; i++){
      float x = x0 + i * (cw + gap);
      bool locked = (i == 1);
      bool hov = !locked && hit(x, cy, cw, ch);
      if(hov) modeSel = i;
      float hv = animStep(1300 + i, hov, 12.0f);            // transform .18s / border .18s
      float lift = -4.0f * hv;
      if(hv > 0.01f) for(int k = 7; k >= 1; k--) ui.quad(x - (float)k * 2.0f, cy + lift - (float)k * 2.0f + 12.0f, cw + (float)k * 4.0f, ch + (float)k * 4.0f, 0, 0, 0, 0.04f * hv);
      vgrad(ui, x, cy + lift, cw, ch, 0.071f, 0.102f, 0.129f, 0.024f, 0.039f, 0.055f, locked ? 0.55f : 0.95f, 16);
      ui.frame(x, cy + lift, cw, ch, 1.0f, BOR_R + (AMB_R - BOR_R) * hv, BOR_G + (AMB_G - BOR_G) * hv, BOR_B + (AMB_B - BOR_B) * hv, locked ? 0.55f : 1.0f);
      if(hv > 0.01f) for(int k = 5; k >= 1; k--) ui.frame(x - (float)k, cy + lift - (float)k, cw + 2.0f * k, ch + 2.0f * k, 1.0f, AMB_R, AMB_G, AMB_B, 0.030f * (float)k * hv);
      ui.textTracked(x + 24, cy + lift + 22, locked ? "UNDER CONSTRUCTION" : "FIND KEYS", locked ? PXS(15.0f) : PXS(19.0f), locked ? 2.4f : 3.6f,
                     locked ? 0.486f : 0.957f, locked ? 0.533f : 0.969f, locked ? 0.576f : 0.976f);
      if(locked){
        ui.text(x + 24, cy + lift + 62, "This mode is still being built.", PXS(11.5f), 0.522f, 0.561f, 0.604f);
        ui.text(x + 24, cy + lift + 84, "It will open in a later update.", PXS(11.5f), 0.522f, 0.561f, 0.604f);
        for(int r = 0; r < 22; r++){
          float qx = x + cw - 108 + (float)r * 0.95f, qw = 64.0f;
          if(qx + qw > x + cw - 2) qw = x + cw - 2 - qx;
          if(qw > 0.0f) ui.quad(qx, cy + lift + 2 + (float)r, qw, 1.4f, AMB_R, AMB_G, AMB_B, 1.0f);
        }
        ui.textTracked(x + cw - 78, cy + lift + 11, "SOON", PXS(8.5f), 1.8f, 0.063f, 0.047f, 0.024f);
      } else {
        const char* pl[5] = { "Keys are scattered across a huge maze.", "Collect every one of them, then reach", "the door and get out. How many keys, and",
                              "how many things are hunting you, depends", "on the difficulty." };
        for(int l = 0; l < 5; l++) ui.text(x + 24, cy + lift + 62 + l * 22, pl[l], PXS(11.5f), 0.545f, 0.604f, 0.659f);
      }
      ui.textTracked(x + 24, cy + lift + ch - 32, locked ? "LOCKED" : "PLAY", PXS(9.0f), 2.6f, AMB_R, AMB_G, AMB_B);
      if(hov && clickNow){ buildPreview(); }
    }
    if(btn3(W * 0.5f, cy + ch + 36.0f, 230, "BACK", "", 2, false, MENU_BTN_H)) goScreen(0, false);
  } else if(state == 3){
    screenBg(W, H, 1.0f);
    // the roster is fixed per difficulty now, so the card says who is coming, not how many
    // the card keeps the plain hunter count: he does not want the roster typed into the GUI
    static const char* SHORT[6] = { "no monster", "3 monsters", "3 monsters, faster", "3 monsters, very fast", "4 monsters", "5 monsters" };
    static const char* TAGS[6] = { "No monster. Learn the maze.", "Three hunters. Slower than your sprint.", "Three hunters, faster. They hear more.",
                                   "Three hunters that almost match your sprint.", "Four hunters at HARD speed.", "Five hunters faster than you can sprint." };
    float top = H * 0.035f;
    ui.textTrackedCentered(W * 0.5f, top, "SELECT DIFFICULTY", PXS(10.0f), 4.6f, 0.435f, 0.490f, 0.533f);
    ui.textTrackedCentered(W * 0.5f, top + 24.0f, TAGS[diffSel], PXS(11.5f), 2.6f, 0.576f, 0.631f, 0.678f);
    float cw = 152, gap = 9, total = 6 * cw + 5 * gap, x0 = (W - total) * 0.5f, y0 = top + 58.0f;
    for(int i = 0; i < 6; i++){
      float x = x0 + i * (cw + gap);
      bool hov = hit(x, y0, cw, 64);
      if(hov) diffSel = i;
      if(hov && clickNow) diffSel = i;
      bool sel = (i == diffSel);
      ui.quad(x, y0, cw, 64, sel ? 0.204f : 0.063f, sel ? 0.133f : 0.090f, sel ? 0.039f : 0.051f, 0.92f);
      float dhv = animStep(1400 + i, hov, 18.0f);            // .diffCard transition .16s
      ui.frame(x, y0, cw, 64, 1.0f,
               sel ? AMB_R : 0.110f + (0.239f - 0.110f) * dhv,
               sel ? AMB_G : 0.157f + (0.345f - 0.157f) * dhv,
               sel ? AMB_B : 0.192f + (0.400f - 0.192f) * dhv, 1.0f);
      if(sel) for(int k = 4; k >= 1; k--) ui.frame(x - (float)k, y0 - (float)k, cw + 2.0f * k, 64 + 2.0f * k, 1.0f, AMB_R, AMB_G, AMB_B, 0.040f * (float)k);
      ui.textTrackedCentered(x + cw * 0.5f, y0 + 9, DIFFS[i].label, PXS(11.0f), 2.0f, sel ? 1.0f : 0.812f, sel ? 0.953f : 0.851f, sel ? 0.874f : 0.886f);
      ui.textTrackedCentered(x + cw * 0.5f, y0 + 27, SHORT[i], PXS(9.0f), 1.0f, 0.443f, 0.502f, 0.549f);
      snprintf(buf, sizeof buf, "%d keys", DIFFS[i].keys);
      ui.textTrackedCentered(x + cw * 0.5f, y0 + 43, buf, PXS(9.0f), 1.0f, AMB_R, AMB_G, AMB_B);
    }
    // .diffStage: the maze you are about to walk into, on a red floor glow
    float sw = std::min(640.0f, W * 0.86f), sh = std::min(300.0f, H * 0.34f);
    float sy = y0 + 82.0f;
    for(int k = 0; k < 10; k++){
      float ew = sw * (0.40f - (float)k * 0.03f), eh = 22.0f - (float)k * 1.8f;
      for(int seg = 0; seg < 26; seg++){
        float a0 = 3.14159265f * (float)seg / 26.0f, a1 = 3.14159265f * (float)(seg + 1) / 26.0f;
        UiVert p0{ W * 0.5f + std::cos(a0) * ew, sy + sh + 8.0f + std::sin(a0) * eh, 0.706f, 0.157f, 0.118f, 0.05f };
        UiVert p1{ W * 0.5f + std::cos(a1) * ew, sy + sh + 8.0f + std::sin(a1) * eh, 0.706f, 0.157f, 0.118f, 0.05f };
        UiVert p2{ W * 0.5f, sy + sh + 8.0f, 0.706f, 0.157f, 0.118f, 0.05f };
        ui.v.push_back(p0); ui.v.push_back(p1); ui.v.push_back(p2);
      }
    }
    {
      float ps = std::min(sh / (float)maze.H, sw / (float)maze.W);
      float px = (W - maze.W * ps) * 0.5f, py = sy + (sh - maze.H * ps) * 0.5f;
      ui.quad(px - 4, py - 4, maze.W * ps + 8, maze.H * ps + 8, 0.016f, 0.024f, 0.031f, 0.85f);
      for(int z = 0; z < maze.H; z++)
        for(int x = 0; x < maze.W; x++){
          if(maze.grid[maze.idx(x, z)] != 1) continue;
          ui.quad(px + x * ps, py + z * ps, ps + 0.5f, ps + 0.5f, 0.157f, 0.196f, 0.231f, 1.0f);
        }
      ui.quad(px + maze.spawnX * ps - 1, py + maze.spawnZ * ps - 1, ps * 2.0f, ps * 2.0f, 1.0f, 1.0f, 1.0f, 1.0f);
      ui.quad(px + maze.exitX * ps - 1, py + maze.exitZ * ps - 1, ps * 2.0f, ps * 2.0f, 0.250f, 0.950f, 0.330f, 1.0f);
      const Diff& d2 = DIFFS[diffSel];
      for(int i = 0; i < d2.keys && i < (int)maze.keyCells.size(); i++){
        int c = maze.keyCells[i];
        ui.quad(px + (c % maze.W) * ps, py + (c / maze.W) * ps, ps + 0.4f, ps + 0.4f, 1.0f, 0.900f, 0.150f, 1.0f);
      }
    }
    // .arrowBtn either side of the stage
    for(int side = 0; side < 2; side++){
      float ax = (side == 0) ? x0 - 62.0f : x0 + total + 8.0f;
      float ay = sy + sh * 0.5f - 27.0f;
      bool hov = hit(ax, ay, 54, 54);
      ui.quad(ax, ay, 54, 54, 0.086f, 0.071f, 0.086f, hov ? 0.75f : 0.75f);
      float ahv = animStep(1500 + side, hov, 18.0f);         // .arrowBtn transition .16s
      ui.frame(ax, ay, 54, 54, 1.0f, 0.239f + (AMB_R - 0.239f) * ahv, 0.208f + (AMB_G - 0.208f) * ahv, 0.239f + (AMB_B - 0.239f) * ahv, 1.0f);
      ui.textCentered(ax + 27, ay + 16, side == 0 ? "<" : ">", PXS(20.0f), 0.718f + (1.0f - 0.718f) * ahv, 0.678f + (1.0f - 0.678f) * ahv, 0.643f + (1.0f - 0.643f) * ahv);
      if(hov && clickNow) diffSel = (diffSel + (side == 0 ? 5 : 1)) % 6;
    }
    // .diffMeta chips
    {
      const Diff& d2 = DIFFS[diffSel];
      char v[5][24]; const char* lab[5] = { "KEYS", "HUNTERS", "FASTEST", "ITS HEARING", "ITS SIGHT" };
      snprintf(v[0], 24, "%d", d2.keys);
      snprintf(v[1], 24, "%d", (int)std::strlen(d2.roster));
      if(d2.monsters){
        // the fastest hunter in the roster, not the difficulty's base speed
        float fast = 0.0f;
        for(const char* r = d2.roster; *r; r++){
          float mul = (*r == 'S') ? 0.60f : (*r == 'K' ? 0.95f : 1.08f);
          fast = std::max(fast, d2.chase * mul);
        }
        snprintf(v[2], 24, "%.1f m/s", fast);
      } else snprintf(v[2], 24, "none");
      if(d2.monsters) snprintf(v[3], 24, "%.0f%%", d2.hear * 100.0f); else snprintf(v[3], 24, "-");
      if(d2.monsters) snprintf(v[4], 24, "%d m", (int)d2.vision); else snprintf(v[4], 24, "-");
      float chipW = 104, cgap = 12, ctotal = 5 * chipW + 4 * cgap, cx0 = (W - ctotal) * 0.5f;
      float cy2 = sy + sh + 22.0f;
      for(int i = 0; i < 5; i++) statChip(cx0 + (float)i * (chipW + cgap), cy2, chipW, v[i], lab[i]);
      float ay2 = cy2 + 62.0f;
      if(btn3(W * 0.5f - 130.0f, ay2, 240, "BACK", "", 2, false)) goScreen(9, false);
      if(btn3(W * 0.5f + 130.0f, ay2, 240, "ENTER MAZEBOUND", "", 1, false)){
        if(modeSel == 0) beginIntro();          // Keys mode opens with the intro cutscene
        else startRun(true);
      }
      if(btn3(W * 0.5f, ay2 + 56.0f, 260, "REGENERATE", "NEW LAYOUT", 0, false)) buildPreview();
    }
  } else if(state == 6){
    drawSettings();
  } else if(state == 8){
    screenBg(W, H, 1.0f);
    float pw = std::min(760.0f, W * 0.92f);
    int rowsC = (A_COUNT + 1) / 2;
    float ph = std::min(H * 0.90f, 96.0f + (float)rowsC * 28.0f + 110.0f);
    float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    panelBox(px, py, pw, ph);
    ui.textTracked(px + 22, py + 16, "CONTROLS", PXS(15.0f), 5.0f, 0.871f, 0.827f, 0.784f);
    ui.quad(px + 1, py + 46, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);
    char kb[32];
    int rows = (A_COUNT + 1) / 2;
    for(int i = 0; i < A_COUNT; i++){
      int col = i / rows, row = i % rows;
      float x = px + 22 + (float)col * (pw * 0.5f - 30.0f), y = py + 60 + (float)row * 28.0f;
      ui.textTracked(x, y + 4, ACTION_LABELS[i], PXS(11.0f), 1.4f, 0.659f, 0.702f, 0.741f);
#ifdef MAZE_GLES2
      keyCell(x + pw * 0.5f - 130.0f, y, 74, touchControlName(i), false);
#else
      keyCell(x + pw * 0.5f - 130.0f, y, 74, Settings::keyName(st.keys[i], kb, sizeof kb), false);
#endif
    }
#ifdef MAZE_GLES2
    ui.text(px + 22, py + ph - 84, "The touch buttons are fixed in this build. Look sensitivity and invert are in SETTINGS > CONTROLS.", PXS(10.0f), 0.420f, 0.384f, 0.349f);
#else
    ui.text(px + 22, py + ph - 84, "Click a key in SETTINGS > CONTROLS to rebind it. Peek with the peek keys to lean around corners.", PXS(10.0f), 0.420f, 0.384f, 0.349f);
#endif
    float footH = MENU_BTN_H + 10.0f;
  ui.quad(px + 1, py + ph - footH, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);
    if(btn3(px + pw - 122, py + ph - 44, 100, "BACK", "", 2, false)) goScreen(0, false);
  } else if(state == 1 || state == 2){
    // #vignette: an inset shadow, banded here; #dangerVignette reddens as a hunter closes in
    {
      const float VW = 190.0f, VS = 2.0f;
      for(float d = 0.0f; d < VW; d += VS){
        float t = 1.0f - d / VW, al = 0.90f * t * t;
        ui.quad(d, 0, VS + 0.6f, (float)H, 0, 0, 0, al);
        ui.quad(W - d - VS, 0, VS + 0.6f, (float)H, 0, 0, 0, al);
        ui.quad(VW, d, W - 2.0f * VW, VS + 0.6f, 0, 0, 0, al);
        ui.quad(VW, H - d - VS, W - 2.0f * VW, VS + 0.6f, 0, 0, 0, al);
      }
    }
    if(danger > 0.02f){
      float a = clampf(danger, 0.0f, 1.0f);
      const float VW = 210.0f, VS = 2.0f;
      for(float d = 0.0f; d < VW; d += VS){
        float t = 1.0f - d / VW, al = a * 0.80f * t * t;
        ui.quad(d, 0, VS + 0.6f, (float)H, 0.55f, 0.03f, 0.02f, al);
        ui.quad(W - d - VS, 0, VS + 0.6f, (float)H, 0.55f, 0.03f, 0.02f, al);
        ui.quad(VW, d, W - 2.0f * VW, VS + 0.6f, 0.55f, 0.03f, 0.02f, al);
        ui.quad(VW, H - d - VS, W - 2.0f * VW, VS + 0.6f, 0.55f, 0.03f, 0.02f, al);
      }
    }
    // ---- left column: the exit code, once a note has taught it to you.
    // The keys, the objective and the clock moved onto the handheld unit (TAB).
    // the flashlight charge is no longer a HUD card: it is drawn into the scene as part of
    // the camera body (drawBattery3D), so the effect pass lands on it
    {
      float udt2 = clampf((float)p->dt, 0.0f, 0.1f);
      battShown += (clampf(battery, 0.0f, 1.0f) - battShown) * (1.0f - std::exp(-15.0f * udt2));  // width .2s
    }
    // #warnIcon: a blinking death's head while the lamp is nearly out
    if(battery < 0.15f){
      float blink = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(uiTime * 6.2832f));   // .5 s alternate -> 1 s period
      ui.textCentered(W * 0.5f, 14.0f, "!", PXS(24.0f), 1.0f * blink, 0.231f * blink, 0.188f * blink);
    }
    if(st.showFps){
      snprintf(buf, sizeof buf, "%d FPS", (int)(fps + 0.5f));
      ui.text(W - 166.0f, 78.0f, buf, PXS(10.5f), 0.420f, 0.600f, 0.380f);
    }
    // ---- #crosshair, with the .hot state when the crosshair is on something usable
    if(st.crosshair){
      bool hot = (nearNote >= 0 && !noteOpen && !hidden) || (nearVent && !enc.active) || lookKey >= 0 || lookBatt >= 0 ||
                 (nearDoor && invKeys > 0 && !doorOpen) ||
                 (nearDoor && keysTaken >= keysNeeded && !doorOpen && aimedAt(doorX, doorZ, 0.966f));
      float hv = animStep(2001, hot, 20.0f);              // transform .15s
      float cr = 2.5f * (1.0f + 0.9f * hv);
      ui.disc(W * 0.5f, H * 0.5f, cr, 1.0f,
              0.871f + (0.839f - 0.871f) * hv, 0.788f + (0.588f - 0.788f) * hv, 0.75f + (0.95f - 0.75f) * hv,
              (int)(18 + 2 * hv));
    }
    // #peekCue
    if(std::fabs(lean) > 0.15f)
      ui.textTrackedCentered(W * 0.5f, H * 0.44f, lean < 0 ? "PEEK LEFT" : "PEEK RIGHT", PXS(10.0f), 3.4f, AMB_R, AMB_G, AMB_B);
    // ---- #prompt: the click cue, amber left border
    {
      const char* pr = nullptr;
#ifdef MAZE_GLES2
      if(nearNote >= 0 && !noteOpen && !hidden) pr = "USE - READ THE NOTE";
      else if(nearDoor && inserting) pr = "TURNING THE KEY";
      else if(nearDoor && keysTaken >= keysNeeded && !doorOpen) pr = "USE - OPEN THE DOOR";
      else if(nearDoor && invKeys > 0 && !doorOpen) pr = "USE - TURN THE KEY";
#else
      if(nearNote >= 0 && !noteOpen && !hidden) pr = "CLICK - READ THE NOTE";
      else if(nearDoor && inserting) pr = "TURNING THE KEY";
      else if(nearDoor && keysTaken >= keysNeeded && !doorOpen) pr = "CLICK - OPEN THE DOOR";
      else if(nearDoor && invKeys > 0 && !doorOpen) pr = "CLICK - TURN THE KEY";
#endif
      if(pr){
        float pw2 = ui.trackedWidth(pr, PXS(12.5f), 2.0f) + 36.0f;
        float pxx = W * 0.5f - pw2 * 0.5f, pyy = H * 0.81f - 34.0f;
        ui.quad(pxx, pyy, pw2, 34.0f, 0.047f, 0.039f, 0.047f, 0.80f);
        ui.frame(pxx, pyy, pw2, 34.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.12f);
        ui.quad(pxx, pyy, 2.0f, 34.0f, AMB_R, AMB_G, AMB_B, 1.0f);
        ui.textTrackedCentered(W * 0.5f, pyy + 9.0f, pr, PXS(12.5f), 2.0f, 0.941f, 0.906f, 0.863f);
      }
    }
    // ---- #toast, amber top border, top right, one line at a time
    {
      if(!toasts.empty()){
        const Toast& t = toasts.front();
        float fade = t.t > 2.4f ? clampf(1.0f - (t.t - 2.4f) / 0.8f, 0.0f, 1.0f) : 1.0f;
        char line[160];
        if(t.count > 1) snprintf(line, sizeof line, "%s   X%d", t.text.c_str(), t.count);
        else snprintf(line, sizeof line, "%s", t.text.c_str());
        float tw2 = ui.trackedWidth(line, PXS(12.5f), 1.2f) + 44.0f;
        float txx = W - 22.0f - tw2, ty = 20.0f;
        ui.quad(txx, ty, tw2, 40.0f, 0.039f, 0.035f, 0.043f, 0.88f * fade);
        ui.frame(txx, ty, tw2, 40.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.10f * fade);
        ui.quad(txx, ty, tw2, 2.0f, AMB_R, AMB_G, AMB_B, fade);
        ui.text(txx + 22.0f, ty + 12.0f, line, PXS(12.5f), 0.949f * fade, 0.914f * fade, 0.871f * fade);
      }
    }
    // ---- paper overlays: #noteOverlay, #mapOverlay, #keypadOverlay
    ui.flush(p->width, p->height);
    if(noteOpen && noteIdx >= 0){
      ui.quad(0, 0, (float)W, (float)H, 0, 0, 0, 0.72f);
      float pw2 = 460, ph2 = 330, pxx = (W - pw2) * 0.5f, pyy = (H - ph2) * 0.5f;
      paperBox(pxx, pyy, pw2, ph2, -0.8f);
      const std::string& t = notes[noteIdx].text;
      float ly2 = pyy + 34.0f;
      size_t start = 0;
      while(start <= t.size()){
        size_t nl = t.find('\n', start);
        std::string line = t.substr(start, (nl == std::string::npos ? t.size() : nl) - start);
        if(!line.empty()) ui.text(pxx + 38, ly2, line.c_str(), PXS(14.0f), 0.165f, 0.141f, 0.098f);
        ly2 += 25.0f;
        if(nl == std::string::npos) break;
        start = nl + 1;
      }
#ifdef MAZE_GLES2
      ui.textTrackedCentered(W * 0.5f, pyy + ph2 - 28.0f, "TAP THE NOTE TO PUT IT DOWN", PXS(10.5f), 1.2f, 0.416f, 0.376f, 0.314f);
#else
      ui.textTrackedCentered(W * 0.5f, pyy + ph2 - 28.0f, "CLICK OR ESC - PUT IT DOWN", PXS(10.5f), 1.2f, 0.416f, 0.376f, 0.314f);
#endif
    }
    ui.flush(p->width, p->height);
    // ---- #breathOverlay
    ui.flush(p->width, p->height);
    if(enc.active){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.01f, 0.01f, 0.45f);
      float ow = 400.0f, ox2 = W * 0.5f - ow * 0.5f, oy = H * 0.72f;
      ui.textTrackedCentered(W * 0.5f, oy, enc.listening ? "HOLD YOUR BREATH" : "IT IS LISTENING", PXS(15.0f), 4.5f,
                             enc.listening ? 0.95f : 0.80f, enc.listening ? 0.95f : 0.75f, enc.listening ? 0.95f : 0.72f);
      ui.textTracked(ox2, oy + 30.0f, "BREATH", PXS(8.5f), 2.2f, 0.490f, 0.455f, 0.420f);
      meterBar(ox2, oy + 44.0f, ow, 9.0f, enc.breath / 100.0f, 0.435f, 0.702f, 0.847f);
      ui.textTracked(ox2, oy + 60.0f, "IT IS LISTENING", PXS(8.5f), 2.2f, 0.490f, 0.455f, 0.420f);
      meterBar(ox2, oy + 74.0f, ow, 9.0f, enc.susp / 100.0f, 0.851f, 0.290f, 0.227f);
#ifdef MAZE_GLES2
      ui.textTrackedCentered(W * 0.5f, oy + 94.0f, "HOLD JUMP TO HOLD YOUR BREATH.", PXS(9.5f), 1.2f, 0.427f, 0.392f, 0.361f);
#else
      ui.textTrackedCentered(W * 0.5f, oy + 94.0f, "HOLD THE JUMP KEY TO HOLD YOUR BREATH. BREATHE ONLY WHEN IT IS DISTRACTED.", PXS(9.5f), 1.2f, 0.427f, 0.392f, 0.361f);
#endif
    }
    if(hidden && !enc.active)
      ui.textTrackedCentered(W * 0.5f, 18.0f, "HIDDEN", PXS(11.0f), 3.0f, 0.545f, 0.851f, 0.604f);
    // ---- #pauseMenu
    ui.flush(p->width, p->height);
    if(state == 2){
      screenBg(W, H, 1.0f);
      titleBlock(W * 0.5f, H * 0.10f, "PAUSED", "GAME PAUSED");
      const char* pitems[4] = { "RESUME", "SETTINGS", "RESTART", "MAIN MENU" };
      for(int i = 0; i < 4; i++){
        float py0 = std::max(H * 0.36f, (H - 4.0f * STACK_PITCH) * 0.5f);
        float y = py0 + (float)i * STACK_PITCH;
        int kind = (i == 0) ? 1 : (i == 3 ? 2 : 0);
        float w2 = (kind == 2) ? 230.0f : 330.0f;
        bool hov = hit(W * 0.5f - w2 * 0.5f, y, w2, MENU_BTN_H);
        if(hov) pauseSel = i;
        if(btn3(W * 0.5f, y, w2, pitems[i], "", kind, pauseSel == i && !hov, MENU_BTN_H)){
          if(i == 0) state = 1;
          else if(i == 1){ setTab = 0; setRow = 0; rebindAction = -1; settingsReturn = 2; state = 6; }
          else if(i == 2) startRun(false);
          else state = 0;
        }
      }
    }
  } else {
    screenBg(W, H, 1.0f);
    bool win = (state == 4);
    endTitle(W * 0.5f, H * 0.18f, win ? "YOU ESCAPED" : "IT FOUND YOU", win);
    char line[160];
    if(win){
      snprintf(line, sizeof line, "%02d:%02d", (int)timeSec / 60, (int)timeSec % 60);
      ui.textTracked(W * 0.5f - 150.0f, H * 0.34f, "TIME", PXS(12.0f), 3.4f, 0.553f, 0.518f, 0.478f);
      ui.textTracked(W * 0.5f + 20.0f, H * 0.34f, line, PXS(12.0f), 3.4f, 0.886f, 0.839f, 0.784f);
      ui.textTracked(W * 0.5f - 150.0f, H * 0.34f + 30.0f, "DIFFICULTY", PXS(12.0f), 3.4f, 0.553f, 0.518f, 0.478f);
      ui.textTracked(W * 0.5f + 20.0f, H * 0.34f + 30.0f, DIFFS[diffSel].label, PXS(12.0f), 3.4f, 0.886f, 0.839f, 0.784f);
      if(newBest) ui.textTrackedCentered(W * 0.5f, H * 0.34f + 66.0f, "NEW BEST TIME", PXS(11.0f), 3.0f, AMB_R, AMB_G, AMB_B);
    } else {
      snprintf(line, sizeof line, "KEYS FOUND %d/%d   -   SURVIVED %02d:%02d ON %s", keysTaken, keysNeeded,
               (int)timeSec / 60, (int)timeSec % 60, DIFFS[diffSel].label);
      ui.textTrackedCentered(W * 0.5f, H * 0.34f, line, PXS(12.0f), 2.4f, 0.553f, 0.518f, 0.478f);
    }
    const char* eitems[2] = { win ? "PLAY AGAIN" : "RESTART", "MAIN MENU" };
    for(int i = 0; i < 2; i++){
      float ey0 = std::max(H * 0.48f, (H - 2.0f * STACK_PITCH) * 0.5f);
      float y = ey0 + (float)i * STACK_PITCH;
      int kind = (i == 0) ? 1 : 2;
      float w2 = (kind == 2) ? 230.0f : 330.0f;
      bool hov = hit(W * 0.5f - w2 * 0.5f, y, w2, MENU_BTN_H);
      if(hov) endSel = i;
      if(btn3(W * 0.5f, y, w2, eitems[i], "", kind, endSel == i && !hov, MENU_BTN_H)){
        if(i == 0) startRun(false);
        else state = 0;
      }
    }
  }
  ui.flush(p->width, p->height);
}

void Game::drawBootLayers(float W, float H){
  // #loadingScreen, then the #fader fading the menu in
  if(loadT > 0.0f){
    const int LB = 26;
    for(int i = 0; i < LB; i++){
      float t = (float)i / (float)(LB - 1);
      ui.quad(0, (float)H * t - 1.0f, (float)W, (float)H / (float)(LB - 1) + 2.0f,
              0.055f + (0.008f - 0.055f) * t, 0.110f + (0.016f - 0.110f) * t, 0.149f + (0.024f - 0.149f) * t, 1.0f);
    }
    ui.textTrackedCentered(W * 0.5f, H * 0.40f, "MAZEBOUND", PXS(44.0f), 10.5f, 0.933f, 0.953f, 0.965f);
    ui.textTrackedCentered(W * 0.5f, H * 0.52f, "LOADING", PXS(11.0f), 4.6f, 0.482f, 0.533f, 0.580f);
    ui.quad(W * 0.5f - 90.0f, H * 0.58f, 180.0f, 2.0f, 0.086f, 0.133f, 0.169f, 1.0f);
    float bt = fmodf(uiTime, 1.1f) / 1.1f;
    bt = bt < 0.5f ? 2.0f * bt * bt : 1.0f - 2.0f * (1.0f - bt) * (1.0f - bt);   // ease-in-out
    ui.quad(W * 0.5f - 90.0f + (-1.10f + bt * 3.70f) * 72.0f, H * 0.58f, 72.0f, 2.0f, AMB_R, AMB_G, AMB_B, 1.0f);
  } else if(fadeT > 0.0f){
    ui.quad(0, 0, (float)W, (float)H, 0, 0, 0, clampf(fadeT, 0.0f, 1.0f));
  }
}

void Game::buildPreview(){
  // the maze the difficulty screen shows is the maze the run uses
  static uint32_t rolls = 0;
  rolls++;
  runSeed = 0xC0FFEEu + (uint32_t)(time(nullptr) & 0xffff) + rolls * 7919u;
  buildWorld(runSeed);
  state = 3;   // re-roll the preview in place: this is not a screen change
}

void Game::startRun(bool keepMaze){
  if(!keepMaze){ runSeed = 0xC0FFEEu + (uint32_t)(time(nullptr) & 0xffff); buildWorld(runSeed); }
  const Diff& d = DIFFS[diffSel];
  keysNeeded = d.keys; keysTaken = 0;
  keys.clear();
  for(int i = 0; i < keysNeeded && i < (int)maze.keyCells.size(); i++){
    int c = maze.keyCells[i];
    keys.push_back(Key{ (c % maze.W + 0.5f) * CELL, (c / maze.W + 0.5f) * CELL, false });
  }
  doorX = (maze.exitX + 0.5f) * CELL;
  doorZ = (maze.exitZ + 0.5f) * CELL;
  // the door has to face the corridor that actually leads into the exit cell, so pick the
  // direction with the longest open run and turn the whole frame square to it
  doorYaw = 0.0f;
  {
    static const int nbx[4] = { 1, -1, 0, 0 }, nbz[4] = { 0, 0, 1, -1 };
    int bestLen = 0, bestK = -1;
    for(int k = 0; k < 4; k++){
      int len = 0;
      while(len < 40 && !maze.isWall(maze.exitX + nbx[k] * (len + 1), maze.exitZ + nbz[k] * (len + 1))) len++;
      if(len > bestLen){ bestLen = len; bestK = k; }
    }
    // turn the frame so its normal points down the corridor that leads in
    if(bestK >= 0) doorYaw = std::atan2((float)nbx[bestK], (float)nbz[bestK]);
  }
  netWorldSeed = runSeed; netWorldDiff = diffSel;   // what a joining client is told to build
  netBuildHash = netWorldHash();
  doorOpen = false;
  monsters.clear();
  for(int i = 0; d.roster[i] && i < (int)maze.monsterCells.size(); i++){
    int c = maze.monsterCells[i];
    Monster mn;
    char ch = d.roster[i];
    mn.kind = (ch == 'B') ? KIND_BAT : (ch == 'K' ? KIND_SKEL : KIND_SLIME);
    // each kind has its own body and its own senses on top of the difficulty's numbers
    if(mn.kind == KIND_SLIME){ mn.speedMul = 0.60f; mn.visionMul = 0.85f; mn.loseMul = 1.0f; }
    else if(mn.kind == KIND_SKEL){ mn.speedMul = 0.95f; mn.visionMul = 0.75f; mn.loseMul = 0.30f; }
    else { mn.speedMul = 1.08f; mn.visionMul = 1.00f; mn.loseMul = 1.00f; }
    mn.x = (c % maze.W + 0.5f) * CELL;
    mn.z = (c / maze.W + 0.5f) * CELL;
    mn.speed = d.patrol * mn.speedMul;
    monsters.push_back(mn);
  }
  {
    // a trace of the roster as it was actually spawned, not as the table reads
    char rb[256]; int off = 0;
    for(size_t i = 0; i < monsters.size() && off < 200; i++){
      const Monster& mn = monsters[i];
      off += snprintf(rb + off, sizeof rb - off, "%s%s %.2f/%.2f m/s", i ? ", " : "",
                      KIND_NAME[mn.kind], d.patrol * mn.speedMul, d.chase * mn.speedMul);
    }
    fprintf(stderr, "hunters: %d [%s]\n", (int)monsters.size(), monsters.empty() ? "none" : rb);
  }
  // vents are gone: nothing is placed, so there is nowhere to hide and no vent encounter
  vents.clear();
  // no loose batteries: they come out of the furniture now, so nothing is scattered on the floor
  batteries.clear();
  // notes on the floor; one of them tells you the door takes keys
  notes.clear();
  noteOpen = mapOpen = false; noteIdx = -1;
  for(int i = 0; i < 4; i++) inv[i] = -1;
  invSel = 0; boostT = 0.0f; flashT = 0.0f; zoomT = 0.0f;
  // the loot is a pure function of the seed, not of how much generator state earlier code used:
  // otherwise two machines that build the same maze from the same seed place different furniture
  seedRng(runSeed ^ 0x9E3779B9u);
  spawnRoomItems(true);
  CrashLog::note("world built: seed=%u rooms=%d pieces=%d", (unsigned)runSeed, (int)maze.rooms.size(), (int)roomItems.size());
  {
    char cb[128];
    snprintf(cb, sizeof cb, "THE DOOR TAKES KEYS, NOT CODES.\n\nFIND EVERY ONE OF THEM, CARRY THEM TO\nTHE LOCK AND TURN THEM IN. NO KEY, NO WAY OUT.");
    const char* other[2] = {
      "DAY 11.\n\nIT DOES NOT SEE WELL IN THE DARK,\nBUT IT HEARS EVERY STEP YOU TAKE.\n\nWALK SLOWLY. CROUCH WHEN YOU CAN.",
      "DAY 19.\n\nIT CANNOT SEE FAR, BUT NOISE\nCARRIES. RUN AND IT KNOWS WHERE\nYOU ARE. WALK. CROUCH. STAY QUIET."
    };
    int made = 0;
    for(int tries = 0; tries < 4000 && made < 3; tries++){
      int x = 1 + randi(maze.W - 2), z = 1 + randi(maze.H - 2);
      if(maze.isWall(x, z)) continue;
      int sdx = x - maze.spawnX, sdz = z - maze.spawnZ;
      if(sdx * sdx + sdz * sdz < 36) continue;
      bool near = false;
      for(auto& n : notes){
        float ddx = n.x - (x + 0.5f) * CELL, ddz = n.z - (z + 0.5f) * CELL;
        if(ddx * ddx + ddz * ddz < 10.0f * 10.0f){ near = true; break; }
      }
      if(near) continue;
      Note n;
      n.x = (x + 0.5f) * CELL; n.z = (z + 0.5f) * CELL;
      if(made == 0){ n.text = cb; n.code = true; }
      else n.text = other[made - 1];
      notes.push_back(n);
      made++;
    }
  }
  motes.clear();
  for(int i = 0; i < 20; i++){
    Mote m;
    m.x = pos.x + (frand() - 0.5f) * 12.0f;
    m.z = pos.z + (frand() - 0.5f) * 12.0f;
    m.y = 0.4f + (frand()) * 2.2f;
    m.vy = 0.03f + (frand()) * 0.05f;
    m.ph = frand() * 6.28f;
    motes.push_back(m);
  }
  enc = Encounter();
  hideX = hideZ = 0;
  lean = 0;
  hidden = false;
  cans.clear();
  crouching = false; grounded = true; vy = 0.0f; eyeY = 1.62f; canCooldown = 0.0f;
  state = 1;
  winT = 0;
}

void Game::init(Platform* pl){
  crumb("init begin");
  p = pl;
  ui.init();
#ifdef MAZE_GLES2
  // ES 2.0 has no glBlitFramebuffer, so the present step draws the finished frame as one textured
  // triangle. Same picture, one extra pass, and nothing on the desktop path changes.
  static const char* ES2_QUAD_VS =
    "#version 100\nattribute vec2 aPos;\nvarying vec2 vUV;\n"
    "void main(){ vUV=aPos*0.5+0.5; gl_Position=vec4(aPos,0.0,1.0); }\n";
  blitProg = uiLink(
    ES2_QUAD_VS,
    "#version 100\nprecision mediump float; varying vec2 vUV; uniform sampler2D uTex;\n"
    "void main(){ gl_FragColor=texture2D(uTex,vUV); }\n");
  {
    // its own screen-sized quad in clip space, so the present does not depend on any scene geometry
    static const float quad[24] = { -1,-1,0,0,  1,-1,1,0,  1,1,1,1,  -1,-1,0,0,  1,1,1,1,  -1,1,0,1 };
    glGenVertexArrays(1, &blitVao);
    glGenBuffers(1, &blitVbo);
    glBindVertexArray(blitVao);
    glBindBuffer(GL_ARRAY_BUFFER, blitVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }
#endif
  worldProg = uiLink(WORLD_VS, WORLD_FS);
  propProg = uiLink(PROP_VS, WORLD_FS);
#ifdef MAZE_GLES2
  skyProg = uiLink(ES2_QUAD_VS, SKY_FS);
  fxProg = uiLink(ES2_QUAD_VS, FX_FS);
#else
  skyProg = uiLink(SKY_VS, SKY_FS);
  fxProg = uiLink(SKY_VS, FX_FS);
#endif
  devProg = uiLink(DEV_VS, DEV_FS);
  {
    glGenVertexArrays(1, &devVao);
    glGenBuffers(1, &devVbo);
    glBindVertexArray(devVao);
    glBindBuffer(GL_ARRAY_BUFFER, devVbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 5 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
    glBindVertexArray(0);
  }
  {
    const float V[] = {
      -0.5f,-0.5f,-0.5f, 0,0,-1, 0,0,  0.5f,-0.5f,-0.5f, 0,0,-1, 1,0,  0.5f,0.5f,-0.5f, 0,0,-1, 1,1,
      -0.5f,-0.5f,-0.5f, 0,0,-1, 0,0,  0.5f,0.5f,-0.5f, 0,0,-1, 1,1, -0.5f,0.5f,-0.5f, 0,0,-1, 0,1,
       0.5f,-0.5f, 0.5f, 0,0,1, 0,0, -0.5f,-0.5f, 0.5f, 0,0,1, 1,0, -0.5f,0.5f, 0.5f, 0,0,1, 1,1,
       0.5f,-0.5f, 0.5f, 0,0,1, 0,0, -0.5f,0.5f, 0.5f, 0,0,1, 1,1,  0.5f,0.5f, 0.5f, 0,0,1, 0,1,
      -0.5f,-0.5f, 0.5f, -1,0,0, 0,0, -0.5f,-0.5f,-0.5f, -1,0,0, 1,0, -0.5f,0.5f,-0.5f, -1,0,0, 1,1,
      -0.5f,-0.5f, 0.5f, -1,0,0, 0,0, -0.5f,0.5f,-0.5f, -1,0,0, 1,1, -0.5f,0.5f, 0.5f, -1,0,0, 0,1,
       0.5f,-0.5f,-0.5f, 1,0,0, 0,0,  0.5f,-0.5f, 0.5f, 1,0,0, 1,0,  0.5f,0.5f, 0.5f, 1,0,0, 1,1,
       0.5f,-0.5f,-0.5f, 1,0,0, 0,0,  0.5f,0.5f, 0.5f, 1,0,0, 1,1,  0.5f,0.5f,-0.5f, 1,0,0, 0,1,
      -0.5f,0.5f,-0.5f, 0,1,0, 0,0,  0.5f,0.5f,-0.5f, 0,1,0, 1,0,  0.5f,0.5f, 0.5f, 0,1,0, 1,1,
      -0.5f,0.5f,-0.5f, 0,1,0, 0,0,  0.5f,0.5f, 0.5f, 0,1,0, 1,1, -0.5f,0.5f, 0.5f, 0,1,0, 0,1,
      -0.5f,-0.5f, 0.5f, 0,-1,0, 0,0,  0.5f,-0.5f, 0.5f, 0,-1,0, 1,0,  0.5f,-0.5f,-0.5f, 0,-1,0, 1,1,
      -0.5f,-0.5f, 0.5f, 0,-1,0, 0,0,  0.5f,-0.5f,-0.5f, 0,-1,0, 1,1, -0.5f,-0.5f,-0.5f, 0,-1,0, 0,1,
    };
    glGenVertexArrays(1, &cubeVao);
    GLuint vb = 0; glGenBuffers(1, &vb);
    glBindVertexArray(cubeVao);
    glBindBuffer(GL_ARRAY_BUFFER, vb);
    glBufferData(GL_ARRAY_BUFFER, sizeof(V), V, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
  }
  glGenVertexArrays(1, &skyVao);
  {   // three corners in one small buffer, so the sky needs no gl_VertexID
    static const float corners[6] = { 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 2.0f };
    GLuint skyVbo = 0;
    glGenBuffers(1, &skyVbo);
    glBindVertexArray(skyVao);
    glBindBuffer(GL_ARRAY_BUFFER, skyVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }
  g_assetRoot = p->assetRoot();
#ifndef MAZE_GLES2
  upd::init(g_assetRoot.empty() ? std::string(".") : g_assetRoot);
  if(!p->headless() && !getenv("MAZE_NO_UPDATE_CHECK")) upd::startCheck(false);      // never on the path to the menu
#endif
  crumb(("init asset root " + g_assetRoot).c_str());
  floorTex = texFromFile("assets/textures/floor.jpg", makeFloorTexture());
  wallTex = texFromFile("assets/textures/wall.jpg", makeWallTexture());
  metalTex = texFromFile("assets/textures/metal.jpg", wallTex);
  crumb("init textures done");
  objLoad(g_assetRoot + "assets/models/key.obj", mKey);
  objLoad(g_assetRoot + "assets/models/door.obj", mDoor);
  objLoad(g_assetRoot + "assets/models/battery.obj", mBattery);
  objLoad(g_assetRoot + "assets/models/can.obj", mCan);
  objLoad(g_assetRoot + "assets/models/grate.obj", mGrate);
  objLoad(g_assetRoot + "assets/models/keypad.obj", mKeypad);
  objLoad(g_assetRoot + "assets/models/note.obj", mNote);
  {
    // the three items with no model file: a bottle, the ultra flash, and the egg timer, built as
    // surfaces of revolution so each one is a real object you can walk round, not a tinted cube
    static const float bottle[] = { 0.00f,0.00f, 0.42f,0.00f, 0.44f,0.05f, 0.44f,1.00f, 0.34f,1.20f,
                                    0.17f,1.34f, 0.17f,1.58f, 0.20f,1.60f, 0.20f,1.70f, 0.00f,1.70f };
    static const float flash[]  = { 0.00f,0.00f, 0.30f,0.00f, 0.32f,0.05f, 0.32f,1.10f, 0.40f,1.22f,
                                    0.47f,1.34f, 0.47f,1.44f, 0.40f,1.46f, 0.40f,1.52f, 0.00f,1.52f };
    static const float timer[]  = { 0.00f,0.00f, 0.58f,0.00f, 0.60f,0.06f, 0.56f,0.18f, 0.34f,0.44f,
                                    0.16f,0.60f, 0.12f,0.68f, 0.05f,0.74f, 0.00f,0.76f };
    latheBuild(bottle, 10, 18, mBottle);
    // the battery: a clean cylinder, a darker label band, a cap rim and the terminal on top
    static const float bBody[] = { 0.00f,0.00f, 0.30f,0.00f, 0.30f,0.90f, 0.00f,0.90f };
    static const float bBand[] = { 0.00f,0.30f, 0.315f,0.30f, 0.315f,0.70f, 0.00f,0.70f };
    static const float bCap[]  = { 0.00f,0.88f, 0.32f,0.88f, 0.32f,0.93f, 0.00f,0.93f };
    static const float bTerm[] = { 0.00f,0.93f, 0.11f,0.93f, 0.11f,1.00f, 0.00f,1.00f };
    struct Build { const float* prof; int n; float shade; std::vector<ItemPart>* out; };
    auto add = [](std::vector<ItemPart>& v, const float* pr, int n, float shade){
      ItemPart part; part.shade = shade;
      if(latheBuild(pr, n, 18, part.m)) v.push_back(part);
    };
    add(mBatteryP, bBody, 4, 1.00f);
    add(mBatteryP, bBand, 4, 0.62f);
    add(mBatteryP, bCap,  4, 1.25f);
    add(mBatteryP, bTerm, 4, 1.60f);
    // the ultra flash: a gripped body, a flared reflector dish, and a bulb in front of it
    static const float fBody[] = { 0.00f,0.00f, 0.20f,0.00f, 0.20f,0.13f, 0.235f,0.15f, 0.235f,0.21f,
                                   0.20f,0.23f, 0.20f,0.33f, 0.235f,0.35f, 0.235f,0.41f, 0.20f,0.43f,
                                   0.20f,0.55f, 0.00f,0.55f };
    static const float fDish[] = { 0.20f,0.55f, 0.32f,0.66f, 0.46f,0.76f, 0.50f,0.80f, 0.50f,0.84f,
                                   0.42f,0.84f, 0.36f,0.80f, 0.34f,0.78f };
    static const float fBulb[] = { 0.00f,0.80f, 0.09f,0.805f, 0.14f,0.83f, 0.15f,0.87f, 0.13f,0.91f,
                                   0.06f,0.935f, 0.00f,0.94f };
    add(mFlashP, fBody, 12, 1.00f);
    add(mFlashP, fDish, 8, 1.30f);
    add(mFlashP, fBulb, 7, 2.20f);
    // the egg timer: two body rings, the dial face on top, and the winder knob
    static const float tBody[] = { 0.00f,0.00f, 0.42f,0.00f, 0.42f,0.68f, 0.38f,0.70f, 0.00f,0.70f };
    static const float tRing1[] = { 0.00f,0.10f, 0.465f,0.10f, 0.465f,0.20f, 0.00f,0.20f };
    static const float tRing2[] = { 0.00f,0.46f, 0.465f,0.46f, 0.465f,0.56f, 0.00f,0.56f };
    static const float tBezel[] = { 0.00f,0.70f, 0.38f,0.70f, 0.38f,0.735f, 0.00f,0.735f };
    static const float tFace[] = { 0.00f,0.735f, 0.33f,0.735f, 0.33f,0.765f, 0.00f,0.765f };
    static const float tKnob[] = { 0.00f,0.765f, 0.09f,0.765f, 0.09f,0.85f, 0.00f,0.85f };
    add(mTimerP, tBody,  5, 1.00f);
    add(mTimerP, tRing1, 4, 0.60f);
    add(mTimerP, tRing2, 4, 0.60f);
    add(mTimerP, tBezel, 4, 0.45f);
    add(mTimerP, tFace,  4, 2.10f);
    add(mTimerP, tKnob,  4, 0.75f);
    if(getenv("MAZE_ITEM_DEBUG")){
      for(auto& q : mBatteryP) fprintf(stderr, "battery part: h %.3f r %.3f tris %d\n", q.m.height, q.m.radius, q.m.count / 3);
      for(auto& q : mFlashP) fprintf(stderr, "flash part: h %.3f r %.3f tris %d\n", q.m.height, q.m.radius, q.m.count / 3);
      for(auto& q : mTimerP) fprintf(stderr, "timer part: h %.3f r %.3f tris %d\n", q.m.height, q.m.radius, q.m.count / 3);
    }
    int tb = 0, tf = 0, tt = 0;
    for(auto& q : mBatteryP) tb += q.m.count / 3;
    for(auto& q : mFlashP) tf += q.m.count / 3;
    for(auto& q : mTimerP) tt += q.m.count / 3;
    fprintf(stderr, "item models: bottle %d tris, flash %d in %d parts, timer %d in %d parts, battery %d in %d parts\n",
            mBottle.count / 3, tf, (int)mFlashP.size(), tt, (int)mTimerP.size(), tb, (int)mBatteryP.size());
  }
  crumb("init item models done");
  objLoad(g_assetRoot + "assets/models/skeleton.obj", monMesh[0]);
  crumb("init monster mesh 0 done");
  objLoad(g_assetRoot + "assets/models/bat.obj", monMesh[1]);
  objLoad(g_assetRoot + "assets/models/slime.obj", monMesh[2]);
  crumb("init monster meshes done");
  skelLoad(g_assetRoot + "assets/models/hunter.skel", skelHunter);
  crumb("init hunter skeleton done");
  {
    // only the slots the loader actually filled: the old line printed anims[3] on a model with
    // three animations, which is an uninitialised read and printed garbage bytes
    char names[4 * 34] = "";
    for(int ai = 0; ai < skelHunter.animCount && ai < 4; ai++){
      if(ai) strncat(names, "|", sizeof names - strlen(names) - 1);
      strncat(names, skelHunter.anims[ai].name, sizeof names - strlen(names) - 1);
    }
    fprintf(stderr, "asset hunter.skel ok=%d verts=%d tris=%d joints=%d anims=%d [%s] h=%.2f\n",
            (int)skelHunter.ok, skelHunter.vertCount, skelHunter.indexCount / 3, skelHunter.jointCount,
            skelHunter.animCount, names, skelHunter.height);
    CrashLog::note("asset hunter.skel ok=%d anims=%d", (int)skelHunter.ok, skelHunter.animCount);
  }
  if(!humanBuild(skelFriend)) fprintf(stderr, "[human] build failed: the friend falls back to boxes\n");
  crumb("init friend model done");
  skelLoad(g_assetRoot + "assets/models/bat.skel", skelBat);
  crumb("init bat skeleton done");
  skelLoad(g_assetRoot + "assets/models/slime.skel", skelSlime);
  crumb("init slime skeleton done");
  hunterTex = texFromFile("assets/models/hunter.png", metalTex);
  {
    const unsigned char wpx[4] = { 255, 255, 255, 255 };
    whiteTex = texFromPixels(1, 1, wpx);
    // a soft round blob for the entity shadows: a square quad reads as a black box on a lit floor,
    // so the shadow carries its own alpha falloff and is drawn with blending on
    {
      const int N = 64;
      std::vector<unsigned char> sp((size_t)N * N * 4);
      for(int y = 0; y < N; y++)
        for(int x = 0; x < N; x++){
          float u = (x + 0.5f) / N * 2.0f - 1.0f, v = (y + 0.5f) / N * 2.0f - 1.0f;
          float r = std::sqrt(u * u + v * v);
          float a = r >= 1.0f ? 0.0f : (1.0f - r); a = a * a * (3.0f - 2.0f * a);
          size_t o = ((size_t)y * N + x) * 4;
          sp[o + 0] = 255; sp[o + 1] = 255; sp[o + 2] = 255; sp[o + 3] = (unsigned char)(a * 255.0f + 0.5f);
        }
      shadowTex = texFromPixels(N, N, sp.data());
    }
  }
  usedAssets = (g_assetRoot.size() > 0);
  ui.loadFont((g_assetRoot + "assets/font.ttf").c_str());
  crumb("init font done");
  // the wavs are loaded either way: the headless verifiers render the hunter cues offline
  if(!getenv("MAZE_NO_AUDIO")) audio.init((g_assetRoot + "assets/audio").c_str());
  else audio.loadAssets((g_assetRoot + "assets/audio").c_str());
  crumb("init audio done");
  cfgPath = g_assetRoot + "settings.cfg";
  if(!p->headless()) st.load(cfgPath);
#ifdef MAZE_GLES2
  // the touch buttons write whatever key an action is bound to, so the log has to show what that is:
  // if these are not the defaults, the phone's settings file has moved them
  mazeGameLog("bindings: fwd %d back %d left %d right %d run %d crouch %d jump %d interact %d flash %d throw %d peekL %d peekR %d pause %d zoom %d device %d slots %d %d %d %d",
              st.keys[A_FWD], st.keys[A_BACK], st.keys[A_LEFT], st.keys[A_RIGHT], st.keys[A_RUN], st.keys[A_CROUCH],
              st.keys[A_JUMP], st.keys[A_INTERACT], st.keys[A_FLASH], st.keys[A_THROW], st.keys[A_PEEK_L], st.keys[A_PEEK_R],
              st.keys[A_PAUSE], st.keys[A_ZOOM], st.keys[A_DEVICE], st.keys[A_SLOT1], st.keys[A_SLOT2], st.keys[A_SLOT3], st.keys[A_SLOT4]);
#endif
#ifdef MAZE_GLES2
  // a saved binding to a mouse button is meaningless on a phone and is how a stray tap in CONTROLS
  // could make a menu tap throw: put every mouse-bound action back to what it ships with
  for(int a = 0; a < A_COUNT; a++){
    if(st.keys[a] < 0 && st.keys[a] != ACTION_DEFAULT_KEYS[a]){
      mazeGameLog("bindings: action %d was bound to mouse %d, reset to %d", a, st.keys[a], ACTION_DEFAULT_KEYS[a]);
      st.keys[a] = ACTION_DEFAULT_KEYS[a];
    }
  }
#endif
  if(st.full){ p->setFullscreen(true); p->setResolution(RES_MODES[st.resIdx].w, RES_MODES[st.resIdx].h); }   // fullscreen by default
  st.clampAll();
#ifdef MAZE_GLES2
  st.toLive();                    // the saved layout is what the phone draws and hit-tests
  fixPauseOverlap();
  mazeGameLog("layout: stick %.3f,%.3f r %.3f | use %.3f,%.3f r %.3f | throw %.3f,%.3f r %.3f",
              mobileui::live().x[0], mobileui::live().y[0], mobileui::live().r[0],
              mobileui::live().x[mobileui::slotOfAction(mobileui::A_USE)], mobileui::live().y[mobileui::slotOfAction(mobileui::A_USE)], mobileui::live().r[mobileui::slotOfAction(mobileui::A_USE)],
              mobileui::live().x[mobileui::slotOfAction(mobileui::A_THROW)], mobileui::live().y[mobileui::slotOfAction(mobileui::A_THROW)], mobileui::live().r[mobileui::slotOfAction(mobileui::A_THROW)]);
#endif
  audio.setVolumes(st.volume, st.sfxVol, st.monVol);
  crumb("init world build begin");
  buildWorld(1234567u);
  crumb("init done");
}

void Game::saveCfg(){
  if(p->headless() && !getenv("MAZE_ALLOW_SAVE")) return;
  st.clampAll();
  st.save(cfgPath);
}

static int tabRows(int tab){
  switch(tab){
    case 0: return 12;  // preset, render scale, GUI scale, device size, power bar size, distance, fov, brightness, antialiasing, fullscreen, resolution, reset
    case 1: return 4;   // master, effects, monster, test
#ifdef MAZE_GLES2
    case 2: return A_COUNT + 3;   // the controls he uses, sensitivity, invert, edit layout
#else
    case 2: return A_COUNT + 2;   // bindings, sensitivity, invert
#endif
#ifdef MAZE_GLES2
    case 3: return 4;  // bob, crosshair, fps, reset
#else
    case 3: return 5;  // bob, crosshair, fps, reset, check for updates
#endif
    default: return 9; // the eight screen effects, then reset
  }
}

void Game::settingsInput(){
  int rows = tabRows(setTab) + (setupMode ? 0 : 1);   // the last row is APPLY, except in setup
  if(rebindAction >= 0){
    if(p->in.pressed[KEY_ESC]){ rebindAction = -1; return; }
    for(int c = 0; c < 512; c++) if(p->in.pressed[c]){ pend.bind(rebindAction, c); rebindAction = -1;  return; }
    for(int b = 0; b < 3; b++) if(p->in.mousePressed[b]){
#ifdef MAZE_GLES2
      // on the phone that click came from a finger on the glass, not from a mouse: ignore it rather
      // than binding the action to a button the phone does not have
      mazeGameLog("bindings: mouse %d ignored on the phone, action %d keeps %d", b + 1, rebindAction, pend.keys[rebindAction]);
      return;
#else
      pend.bind(rebindAction, -(b + 1)); rebindAction = -1;  return;
#endif
    }
    return;
  }
  if(p->in.pressed[KEY_TAB] && !setupMode){ setTab = (setTab + 1) % 5; setRow = 0; return; }
  if(p->in.pressed[KEY_ESC]){ if(setupMode){ setupFinish(false); return; } pend.clampAll();  state = settingsReturn; return; }
  if(setupMode && p->in.pressed[KEY_ENTER] && !p->in.pressed[KEY_LEFT] && !p->in.pressed[KEY_RIGHT]){ /* rows still take ENTER */ }
  if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) setRow = (setRow + 1) % rows;
  if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) setRow = (setRow + rows - 1) % rows;
  int dir = 0;
  if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D]) dir = 1;
  if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A]) dir = -1;
  bool enter = p->in.pressed[KEY_ENTER];
  if(uiClickRow >= 0){ setRow = uiClickRow; uiClickRow = -1; enter = true; }

  if(!setupMode && setRow == rows - 1 && (enter || p->in.pressed[KEY_SPACE])){ applySettings(); return; }

  if(setTab == 0){
    if(setRow == 0 && dir){ pend.applyPreset(pend.preset + dir);  }
    else if(setRow == 1 && dir){ pend.scale = clampf(pend.scale + dir * 0.05f, 0.40f, 1.0f);  }
    else if(setRow == 2 && (dir || enter)){
      if(pend.uiAuto){ pend.uiAuto = false; pend.uiScale = clampf(uiScaleNow(), 0.75f, 1.50f); }
      else if(enter){ pend.uiAuto = true; }
      else pend.uiScale = clampf(pend.uiScale + dir * 0.05f, 0.75f, 1.50f);
      
    }
    else if(setRow == 3 && dir){ pend.devScale = clampf(pend.devScale + dir * 0.05f, 0.70f, 1.60f);  }
    else if(setRow == 4 && dir){ pend.battScale = clampf(pend.battScale + dir * 0.10f, 0.60f, 2.00f);  }
    else if(setRow == 5 && dir){ pend.fogFar = clampf(pend.fogFar + dir * 2.0f, 16.0f, 60.0f);  }
    else if(setRow == 6 && dir){ pend.fov = clampf(pend.fov + dir * 1.0f, 60.0f, 100.0f);  }
    else if(setRow == 7 && dir){ pend.brightness = clampf(pend.brightness + dir * 0.05f, 0.50f, 1.80f);  }
    else if(setRow == 8 && (enter || dir)){ pend.aa = pend.aa ? 0 : 1;  }
    else if(setRow == 9 && (enter || dir)){
      pend.full = !pend.full;
      p->setFullscreen(pend.full);
      pend.full = p->fullscreen();
      if(pend.full) p->setResolution(RES_MODES[pend.resIdx].w, RES_MODES[pend.resIdx].h);
      
    }
    else if(setRow == 10 && dir && pend.full){
      pend.resIdx = (pend.resIdx + dir + RES_COUNT) % RES_COUNT;
      p->setResolution(RES_MODES[pend.resIdx].w, RES_MODES[pend.resIdx].h);
      
    }
    else if(setRow == 11 && enter){ pend.defaults(); p->setFullscreen(false);  }
  } else if(setTab == 1){
    if(setRow == 0 && dir){ pend.volume = (int)clampf((float)pend.volume + dir * 5, 0, 100);  }
    else if(setRow == 1 && dir){ pend.sfxVol = (int)clampf((float)pend.sfxVol + dir * 5, 0, 100);  }
    else if(setRow == 2 && dir){ pend.monVol = (int)clampf((float)pend.monVol + dir * 5, 0, 100);  }
    else if(setRow == 3 && enter){ audio.test(); }
  } else if(setTab == 2){
#ifdef MAZE_GLES2
    if(setRow < A_COUNT){ /* a touch screen has no key to bind: the row names its control */ }
#else
    if(setRow < A_COUNT){ if(enter) rebindAction = setRow; }
#endif
    else if(setRow == A_COUNT && dir){ pend.sens = clampf(pend.sens + dir * 5.0f, 20.0f, 200.0f);  }
    else if(setRow == A_COUNT + 1 && (enter || dir)){ pend.invertY = !pend.invertY;  }
#ifdef MAZE_GLES2
    else if(setRow == A_COUNT + 2 && enter){ openLayoutEditor(); }
#endif
  } else if(setTab == 4){
    if(setRow < Settings::FX_COUNT){
      if(enter){ pend.fxOn[setRow] = pend.fxOn[setRow] ? 0 : 1;  }
      else if(dir){
        if(!pend.fxOn[setRow]){ pend.fxOn[setRow] = 1;  }
        else { pend.fxAmt[setRow] = clampf(pend.fxAmt[setRow] + dir * 0.05f, 0.05f, 1.0f);  }
      }
    } else if(enter){ pend.defaults();  }
  } else {
    if(setRow == 0 && (enter || dir)){ pend.bob = !pend.bob;  }
    else if(setRow == 1 && (enter || dir)){ pend.crosshair = !pend.crosshair;  }
    else if(setRow == 2 && (enter || dir)){ pend.showFps = !pend.showFps;  }
    else if(setRow == 3 && enter){ pend.defaults();  }
#ifndef MAZE_GLES2
    else if(setRow == 4 && enter){ upd::startCheck(true);  }
#endif
  }
}

void Game::applySettings(){
  // nothing on the settings screen takes effect until this runs
  bool wasFull = st.full;
  st = pend;
  st.clampAll();
#ifdef MAZE_GLES2
  st.toLive();
  fixPauseOverlap();
#endif
  audio.setVolumes(st.volume, st.sfxVol, st.monVol);
  if(st.full != wasFull) p->setFullscreen(st.full);
  if(st.full) p->setResolution(RES_MODES[st.resIdx].w, RES_MODES[st.resIdx].h);
  saveCfg();
  pend = st;
  applyFlash = 1.1f;
}

static const int SETUP_TABS[5] = { 0, 4, 2, 3, 1 };   // graphics, effects, controls, gameplay, audio

void Game::setupNext(){
  // confirming a step keeps its edits and walks to the next one; on the last step it finishes
  fprintf(stderr, "setup: confirm step %d of 5\n", setupStep + 1);
  applySettings();
  if(setupStep < 4){
    setupStep++;
    setTab = SETUP_TABS[setupStep];
    setRow = 0;
    pend = st;
  } else setupFinish(true);
}

void Game::setupFinish(bool commit){
  fprintf(stderr, "setup: finish commit=%d done=1\n", (int)commit);
  if(commit) applySettings();
  else pend = st;
  st.setupDone = true;
  saveCfg();
  setupMode = false;
  settingsInit = false;
  goScreen(9, true);
}

#ifndef MAZE_GLES2
void Game::drawUpdatePanel(float W, float H){
  upd::State us = upd::state();
  float pw = std::min(640.0f, W * 0.84f);
  float ph = std::min(250.0f, H * 0.56f);
  float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
  ui.quad(0, 0, W, H, 0.0f, 0.0f, 0.0f, 0.55f);
  panelBox(px, py, pw, ph);
  ui.textTracked(px + 22, py + 16, "UPDATE", PXS(15.0f), 5.0f, 0.871f, 0.827f, 0.784f);
  ui.quad(px + 1, py + 46, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);

  char l1[128] = "", l2[160] = "", l3[200] = "";
  snprintf(l1, sizeof l1, "YOUR BUILD   v%s %s", upd::version(), upd::build());
  if(us.phase == upd::PH_OFFER || us.phase == upd::PH_DOWNLOADING || us.phase == upd::PH_READY || us.phase == upd::PH_FAILED){
    double mb = (double)us.size / (1024.0 * 1024.0);
    snprintf(l2, sizeof l2, "NEW BUILD    v%s %s   -   %.1f MB%s", us.version.c_str(), us.build.c_str(), mb,
             us.exeOnly ? "  (the exe only)" : "");
    snprintf(l3, sizeof l3, "%s", us.title.c_str());
  } else if(us.phase == upd::PH_CHECKING){
    snprintf(l2, sizeof l2, "CHECKING FOR A NEWER BUILD");
  } else if(us.phase == upd::PH_UPTODATE){
    snprintf(l2, sizeof l2, "YOU ARE ON THE NEWEST BUILD");
  } else {
    snprintf(l2, sizeof l2, "NO UPDATE INFORMATION YET");
  }
  ui.textTrackedFit(px + 22, py + 66, l1, PXS(11.0f), 1.6f, pw - 44.0f, 0.780f, 0.741f, 0.702f);
  ui.textTrackedFit(px + 22, py + 88, l2, PXS(11.0f), 1.6f, pw - 44.0f, us.phase == upd::PH_OFFER || us.phase == upd::PH_READY ? AMB_R : 0.780f,
                 us.phase == upd::PH_OFFER || us.phase == upd::PH_READY ? AMB_G : 0.741f,
                 us.phase == upd::PH_OFFER || us.phase == upd::PH_READY ? AMB_B : 0.702f);
  // the release name comes from GitHub, so it can be any length: one line, inside the panel, cut if need be
  if(l3[0]) ui.textTrackedFit(px + 22, py + 110, l3, PXS(9.5f), 1.2f, pw - 44.0f, 0.482f, 0.459f, 0.435f);

  if(us.phase == upd::PH_DOWNLOADING){
    float bx = px + 22, bw = pw - 44, byy = py + 150;
    double tot = (double)(us.total > 0 ? us.total : us.size);
    float t = tot > 0 ? (float)((double)us.done / tot) : 0.0f;
    ui.quad(bx, byy, bw, 10.0f, 0.08f, 0.10f, 0.12f, 0.9f);
    ui.quad(bx, byy, bw * clampf(t, 0.0f, 1.0f), 10.0f, AMB_R, AMB_G, AMB_B, 1.0f);
    char pr[160];
    double dm = (double)us.done / (1024.0 * 1024.0), tm = tot / (1024.0 * 1024.0);
    int secs = us.kbps > 1.0f ? (int)((tot - (double)us.done) / ((double)us.kbps * 1024.0)) : -1;
    if(secs >= 0) snprintf(pr, sizeof pr, "%.1f of %.1f MB   -   %.0f KB/s   -   about %d s left", dm, tm, us.kbps, secs);
    else snprintf(pr, sizeof pr, "%.1f of %.1f MB   -   %.0f KB/s", dm, tm, us.kbps);
    ui.textTrackedFit(bx, byy + 18, pr, PXS(10.0f), 1.4f, bw, 0.741f, 0.702f, 0.663f);
  } else if(us.phase == upd::PH_READY){
    ui.textTrackedFit(px + 22, py + 148, "DOWNLOADED AND CHECKED AGAINST THE PUBLISHED SHA-256", PXS(10.0f), 1.4f, pw - 44.0f, 0.545f, 0.851f, 0.604f);
    ui.textTrackedFit(px + 22, py + 168, "THE GAME WILL CLOSE AND REOPEN ON THE NEW BUILD", PXS(10.0f), 1.4f, pw - 44.0f, 0.741f, 0.702f, 0.663f);
  } else if(us.phase == upd::PH_FAILED){
    ui.textTrackedFit(px + 22, py + 148, us.msg.c_str(), PXS(10.0f), 1.4f, pw - 44.0f, 0.878f, 0.361f, 0.302f);
    ui.textTrackedFit(px + 22, py + 168, "YOUR BUILD IS UNCHANGED", PXS(10.0f), 1.4f, pw - 44.0f, 0.741f, 0.702f, 0.663f);
  }

  float fy = py + ph - 62.0f;
  const bool canDownload = us.phase == upd::PH_OFFER;
  const bool canInstall = us.phase == upd::PH_READY;
  const bool canCancel = us.phase == upd::PH_DOWNLOADING;
  if(canDownload){
    if(btn3(px + pw * 0.5f - 110, fy, 200, "DOWNLOAD", "", 1)) upd::startDownload();
    if(btn3(px + pw * 0.5f + 110, fy, 200, "LATER", "", 2)) updPanel = false;
  } else if(canInstall){
    if(btn3(px + pw * 0.5f - 110, fy, 200, "INSTALL NOW", "", 1)){
      std::string why;
      if(upd::installNow(why)){ p->requestClose(); }
      else {
        upd::State e2 = upd::state();
        (void)e2;
        updPanel = true;
      }
    }
    if(btn3(px + pw * 0.5f + 110, fy, 200, "LATER", "", 2)) updPanel = false;
  } else if(canCancel){
    if(btn3(px + pw * 0.5f, fy, 220, "CANCEL", "", 2)) upd::cancelDownload();
  } else {
    if(btn3(px + pw * 0.5f - 110, fy, 200, "CHECK AGAIN", "", 1)) upd::startCheck(true);
    if(btn3(px + pw * 0.5f + 110, fy, 200, "CLOSE", "", 2)) updPanel = false;
  }
}

bool Game::updatePanelInput(){
  if(p->in.pressed[KEY_ESC] || p->in.pressed[KEY_U]){ updPanel = false; return false; }
  return true;
}
#endif

void Game::drawSettings(){
  int RW = p->width, RH = p->height;
  float uis = uiScaleNow();
  float W = (float)RW / uis, H = (float)RH / uis;
  ui.setScale(uis);
  if(!settingsInit){ pend = st; settingsInit = true; applyFlash = 0.0f; }
  char buf[160], kb[32];
  screenBg(W, H, 1.0f);
  float pw = std::min(760.0f, W * 0.94f);
  int nrows = tabRows(setTab);
#ifdef MAZE_GLES2
  float rowH0 = 46.0f;          // a thumb cannot hit a 36 px row on a 5-inch screen
#else
  float rowH0 = 36.0f;
#endif
  float ph = std::min(H * 0.90f, 96.0f + (float)nrows * rowH0 + (MENU_BTN_H + 32.0f));
  float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
  panelBox(px, py, pw, ph);
  // .panelHead
  ui.textTracked(px + 22, py + 18, setupMode ? "FIRST RUN SETUP" : "SETTINGS", PXS(15.0f), 5.0f, 0.871f, 0.827f, 0.784f);
  snprintf(buf, sizeof buf, "%d FPS", (int)(fps + 0.5f));
  ui.textTracked(px + pw - 22 - ui.trackedWidth(buf, PXS(9.5f), 2.2f), py + 22, buf, PXS(9.5f), 2.2f, 0.302f, 0.349f, 0.384f);
  ui.quad(px + 1, py + 48, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);
  // .tabs
  const char* tabs[5] = { "GRAPHICS", "AUDIO", "CONTROLS", "GAMEPLAY", "EFFECTS" };
  ui.quad(px + 1, py + 49, pw - 2, 40, 0, 0, 0, 0.25f);
  if(setupMode){
    // first run: the five steps as a progress row instead of a tab strip
    char sb[48];
    snprintf(sb, sizeof sb, "STEP %d OF 5", setupStep + 1);
    ui.textTracked(px + 22, py + 62, sb, PXS(11.0f), 2.8f, 0.910f, 0.863f, 0.812f);
    ui.textTracked(px + pw - 22 - ui.trackedWidth(tabs[setTab], PXS(10.5f), 2.6f), py + 63, tabs[setTab], PXS(10.5f), 2.6f, 0.627f, 0.588f, 0.549f);
    float pipW = 56.0f, pipGap = 8.0f, pipsW = pipW * 5.0f + pipGap * 4.0f;
    float ppx = px + (pw - pipsW) * 0.5f;
    for(int i = 0; i < 5; i++){
      float x = ppx + (float)i * (pipW + pipGap);
      bool on = (i == setupStep), done = (i < setupStep);
      ui.quad(x, py + 80, pipW, 3.0f, 1.0f, 1.0f, 1.0f, 0.10f);
      if(on || done) ui.quad(x, py + 80, pipW, 3.0f, AMB_R, AMB_G, AMB_B, on ? 1.0f : 0.45f);
    }
  } else {
    float tx = px + 14, onX = tx + 18, onW = 100.0f;
    float txa[5], twa[5];
    for(int i = 0; i < 5; i++){
      float tw = ui.trackedWidth(tabs[i], PXS(10.5f), 2.6f) + 36.0f;
      txa[i] = tx; twa[i] = tw;
      tx += tw + 2;
    }
    onX = txa[setTab] + 18; onW = twa[setTab] - 36;
    // .tab transition .15s: the underline slides between tabs instead of jumping
    float k = 1.0f - std::exp(-20.0f * clampf((float)p->dt, 0.0f, 0.1f));
    if(tabAnimX < -0.5f){ tabAnimX = onX; tabAnimW = onW; }
    if(tabSlideHold){ tabAnimX = txa[0] + 18.0f + (onX - txa[0] - 18.0f) * 0.45f; tabAnimW = onW; }
    tabAnimX += (onX - tabAnimX) * k; tabAnimW += (onW - tabAnimW) * k;
    for(int i = 0; i < 5 && !setupMode; i++){
      float tw = twa[i], ttx = txa[i];
      bool hov = hit(ttx, py + 49, tw, 40);
      if(hov && clickNow && !setupMode){ setTab = i; setRow = 0; }
      bool on = (setTab == i);
      float tv = animStep(1200 + i, hov, 18.0f);
      float r0 = on ? 0.910f : (0.482f + (0.765f - 0.482f) * tv);
      float g0 = on ? 0.863f : (0.447f + (0.722f - 0.447f) * tv);
      float b0 = on ? 0.812f : (0.412f + (0.678f - 0.412f) * tv);
      ui.textTracked(ttx + 18, py + 62, tabs[i], PXS(10.5f), 2.6f, r0, g0, b0);
    }
    if(!setupMode) ui.quad(tabAnimX, py + 86, tabAnimW, 2, 0.627f, 0.188f, 0.157f, 1.0f);
  }
  ui.quad(px + 1, py + 89, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);
  // .setRow rows
  int rows = tabRows(setTab);
  float rowW = pw - 44.0f, rowL = px + 22.0f, y0 = py + 96.0f;
  float rh = std::min(36.0f, (ph - 170.0f) / (float)std::max(1, rows));
  for(int r = 0; r < rows; r++){
    float y = y0 + (float)r * rh;
    bool hovRow = hit(rowL, y - 4.0f, rowW, rh - 2.0f);
    if(hovRow) setRow = r;
    bool sel = (r == setRow);
    if(sel){
      ui.quad(rowL, y - 4.0f, rowW, rh - 2.0f, 1.0f, 1.0f, 1.0f, 0.035f);
      ui.quad(rowL, y - 4.0f, 2.0f, rh - 2.0f, AMB_R, AMB_G, AMB_B, 0.85f);
    }
    if(r < rows - 1) ui.quad(rowL, y + rh - 5.0f, rowW, 1, 1.0f, 1.0f, 1.0f, 0.045f);
    const char* label = "";
    char val[96] = "";
    float slider = -1.0f;
    bool toggle = false, isKey = false, pillOn = false;
    if(setTab == 0){
      const char* lb[12] = { "QUALITY PRESET", "RENDER SCALE", "GUI SCALE", "DEVICE SIZE", "POWER BAR SIZE",
                             "VIEW DISTANCE", "FIELD OF VIEW", "BRIGHTNESS", "ANTIALIASING", "FULLSCREEN",
                             "RESOLUTION", "RESET DEFAULTS" };
      label = lb[r];
      if(r == 0) snprintf(val, sizeof val, "%s", PRESET_NAMES[pend.preset]);
      else if(r == 1){ snprintf(val, sizeof val, "%d%%", (int)(pend.scale * 100 + 0.5f)); slider = (pend.scale - 0.40f) / 0.60f; }
      else if(r == 2){
        if(pend.uiAuto) snprintf(val, sizeof val, "AUTO %d%%", (int)(uiScaleNow() * 100.0f + 0.5f));
        else { snprintf(val, sizeof val, "%d%%", (int)(pend.uiScale * 100 + 0.5f)); slider = (pend.uiScale - 0.75f) / 0.75f; }
      }
      else if(r == 3){ snprintf(val, sizeof val, "%d%%", (int)(pend.devScale * 100.0f + 0.5f)); slider = (pend.devScale - 0.70f) / 0.90f; }
      else if(r == 4){ snprintf(val, sizeof val, "%d%%", (int)(pend.battScale * 100.0f + 0.5f)); slider = (pend.battScale - 0.60f) / 1.40f; }
      else if(r == 5){ snprintf(val, sizeof val, "%d m", (int)(pend.fogFar + 0.5f)); slider = (pend.fogFar - 16.0f) / 44.0f; }
      else if(r == 6){ snprintf(val, sizeof val, "%d deg", (int)(pend.fov + 0.5f)); slider = (pend.fov - 60.0f) / 40.0f; }
      else if(r == 7){ snprintf(val, sizeof val, "%d%%", (int)(pend.brightness * 100 + 0.5f)); slider = (pend.brightness - 0.50f) / 1.30f; }
      else if(r == 8){ toggle = true; snprintf(val, sizeof val, "%s", pend.aa ? "ON" : "OFF"); }
      else if(r == 9){ toggle = true; snprintf(val, sizeof val, "%s", pend.full ? "ON" : "OFF"); }
      else if(r == 10){
        if(pend.full) snprintf(val, sizeof val, "%s  %dx%d", RES_MODES[pend.resIdx].label, RES_MODES[pend.resIdx].w, RES_MODES[pend.resIdx].h);
        else snprintf(val, sizeof val, "NEEDS FULLSCREEN");
      }
#ifdef MAZE_GLES2
      else snprintf(val, sizeof val, "TAP TO RESET");
#else
      else snprintf(val, sizeof val, "CLICK TO RESET");
#endif
    } else if(setTab == 1){
      const char* lb[4] = { "MASTER VOLUME", "EFFECTS VOLUME", "MONSTER VOLUME", "PLAY A TEST SOUND" };
      label = lb[r];
      if(r == 0){ snprintf(val, sizeof val, "%d%%", pend.volume); slider = pend.volume / 100.0f; }
      else if(r == 1){ snprintf(val, sizeof val, "%d%%", pend.sfxVol); slider = pend.sfxVol / 100.0f; }
      else if(r == 2){ snprintf(val, sizeof val, "%d%%", pend.monVol); slider = pend.monVol / 100.0f; }
      else snprintf(val, sizeof val, "ENTER TO PLAY");
    } else if(setTab == 2){
      if(r < A_COUNT){
        label = ACTION_LABELS[r];
#ifdef MAZE_GLES2
        snprintf(val, sizeof val, "%s", touchControlName(r));
#else
        snprintf(val, sizeof val, "%s", (rebindAction == r) ? "PRESS A KEY..." : Settings::keyName(pend.keys[r], kb, sizeof kb));
        isKey = true;
#endif
      } else if(r == A_COUNT){
#ifdef MAZE_GLES2
        label = "LOOK SENSITIVITY";
#else
        label = "MOUSE SENSITIVITY";
#endif
        snprintf(val, sizeof val, "%d%%", (int)(pend.sens + 0.5f));
        slider = (pend.sens - 20.0f) / 180.0f;
      } else if(r == A_COUNT + 1){
        label = "INVERT LOOK Y";
        toggle = true;
        snprintf(val, sizeof val, "%s", pend.invertY ? "ON" : "OFF");
      }
#ifdef MAZE_GLES2
      else if(r == A_COUNT + 2){
        label = "EDIT LAYOUT";
        snprintf(val, sizeof val, "OPEN");
      }
#endif
    } else if(setTab == 4){
      const char* lb[8] = { "VIGNETTE", "CHROMATIC ABERRATION", "FILM GRAIN", "LOW FOG",
                            "COLD COLOUR GRADE", "VHS GLITCH", "BLOOM", "SCREEN CURVATURE" };
      if(r < 8){
        label = lb[r];
        toggle = true;
        pillOn = pend.fxOn[r] != 0;
        if(pillOn) snprintf(val, sizeof val, "%d%%", (int)(pend.fxAmt[r] * 100.0f + 0.5f));
        else snprintf(val, sizeof val, "OFF");
      } else snprintf(val, sizeof val, "ENTER TO RESET");
    } else {
      const char* lb[5] = { "HEAD BOB", "CROSSHAIR", "SHOW FPS", "RESET DEFAULTS", "CHECK FOR UPDATES" };
      label = lb[r < 5 ? r : 4];
      if(r == 0){ toggle = true; snprintf(val, sizeof val, "%s", pend.bob ? "ON" : "OFF"); }
      else if(r == 1){ toggle = true; snprintf(val, sizeof val, "%s", pend.crosshair ? "ON" : "OFF"); }
      else if(r == 2){ toggle = true; snprintf(val, sizeof val, "%s", pend.showFps ? "ON" : "OFF"); }
#ifndef MAZE_GLES2
      else if(r == 4){
        upd::State us = upd::state();
        if(us.phase == upd::PH_CHECKING) snprintf(val, sizeof val, "CHECKING...");
        else if(us.phase == upd::PH_OFFER) snprintf(val, sizeof val, "v%s %s READY", us.version.c_str(), us.build.c_str());
        else if(us.phase == upd::PH_READY) snprintf(val, sizeof val, "DOWNLOADED, INSTALL");
        else if(us.phase == upd::PH_UPTODATE) snprintf(val, sizeof val, "UP TO DATE");
        else snprintf(val, sizeof val, "CHECK NOW");
      }
#endif
      else snprintf(val, sizeof val, "ENTER TO RESET");
    }
    ui.textTracked(rowL + 10, y + 4, label, PXS(11.5f), 1.6f, sel ? 0.910f : 0.659f, sel ? 0.875f : 0.620f, sel ? 0.839f : 0.580f);
    float rightEdge = rowL + rowW - 12.0f;
    if(setTab == 4 && r < Settings::FX_COUNT){
      // strength bar on the left, switch on the right: drag the bar, click the switch
      float barW = 170.0f, barX = rightEdge - 74.0f - barW;
      float t = clampf(pend.fxAmt[r], 0.0f, 1.0f);
      ui.quad(barX, y + 9.0f, barW, 3.0f, 0.227f, 0.196f, 0.227f, 1.0f);
      ui.quad(barX, y + 9.0f, barW * t, 3.0f, AMB_R, AMB_G, AMB_B, pillOn ? 0.9f : 0.35f);
      float thx = barX + barW * t;
      ui.disc(thx, y + 10.5f, 6.5f, 0.753f, 0.224f, 0.169f, 1.0f, 18);
      char pc[16];
      snprintf(pc, sizeof pc, "%d%%", (int)(t * 100.0f + 0.5f));
      ui.textTracked(barX - 8.0f - ui.trackedWidth(pc, PXS(10.5f), 1.0f), y + 3.5f, pc, PXS(10.5f), 1.0f, 0.847f, 0.784f, 0.714f);
      togglePill(rightEdge - 64.0f, y + 1.0f, pillOn);
      bool onBar2 = mouseX >= barX - 8.0f && mouseX <= barX + barW + 8.0f;
      bool onPill = mouseX >= rightEdge - 70.0f && mouseX <= rightEdge + 6.0f;
      if(hovRow && clickNow && onPill) uiClickRow = r;
      else if(hovRow && (clickNow || p->in.mouse[0]) && onBar2) applySlider(4, r, (mouseX - barX) / barW);
    } else if(slider >= 0.0f){
      float barW = 190.0f, barX = rightEdge - barW - 58.0f;
      ui.quad(barX, y + 9.0f, barW, 3.0f, 0.227f, 0.196f, 0.227f, 1.0f);
      ui.quad(barX, y + 9.0f, barW * clampf(slider, 0.0f, 1.0f), 3.0f, AMB_R, AMB_G, AMB_B, 0.9f);
      float thx = barX + barW * clampf(slider, 0.0f, 1.0f);
      ui.disc(thx, y + 10.5f, 6.5f, 0.753f, 0.224f, 0.169f, 1.0f, 18);
      ui.textTracked(rightEdge - ui.trackedWidth(val, PXS(11.0f), 1.0f), y + 3.0f, val, PXS(11.0f), 1.0f, 0.847f, 0.784f, 0.714f);
      bool onBar = mouseX >= barX - 8.0f && mouseX <= barX + barW + 8.0f;
      if(hovRow && onBar && (clickNow || p->in.mouse[0])) applySlider(setTab, r, (mouseX - barX) / barW);
    } else if(setTab == 0 && r == 0){
      // two arrows either side of the preset name, so the preset can be stepped with the mouse
      // instead of hunting for the arrow keys. Clicking one wraps round the five presets.
      // both arrows sit at fixed spots and the name is right-aligned in a fixed box between them,
      // so stepping from HIGH to DEFAULT does not make the arrows jump under the pointer
      const float ah = 24.0f, aw = 24.0f, boxW = 110.0f;
      float rxc = rightEdge - aw * 0.5f;
      float boxR = rxc - aw * 0.5f - 10.0f;
      float vxc = boxR - ui.trackedWidth(val, PXS(11.0f), 1.0f);
      float lxc = boxR - boxW - 10.0f - aw * 0.5f;
      float ayc = y + 9.0f;
      presetArrowC[0] = lxc; presetArrowC[1] = ayc; presetArrowC[2] = rxc; presetArrowC[3] = ayc;
      auto arrowBtn = [&](float cx, bool leftSide){
        bool hov = mouseX >= cx - aw * 0.5f && mouseX <= cx + aw * 0.5f &&
                   mouseY >= ayc - ah * 0.5f && mouseY <= ayc + ah * 0.5f;
        ui.quad(cx - aw * 0.5f, ayc - ah * 0.5f, aw, ah, 1.0f, 1.0f, 1.0f, hov ? 0.10f : 0.045f);
        ui.frame(cx - aw * 0.5f, ayc - ah * 0.5f, aw, ah, 1.0f, AMB_R, AMB_G, AMB_B, hov ? 0.85f : 0.35f);
        ui.textTrackedCentered(cx, ayc - 8.0f, leftSide ? "<" : ">", PXS(16.0f), 0.0f,
                               hov ? 1.00f : 0.90f, hov ? 0.95f : 0.85f, hov ? 0.88f : 0.80f);
        if(hov && clickNow) pend.applyPreset((pend.preset + (leftSide ? -1 : 1) + PRESET_COUNT) % PRESET_COUNT);
        return hov;
      };
      bool hovL = arrowBtn(lxc, true);
      ui.textTracked(vxc, y + 3.0f, val, PXS(11.0f), 1.0f, 0.847f, 0.784f, 0.714f);
      bool hovR = arrowBtn(rxc, false);
      if(hovRow && clickNow && !hovL && !hovR) uiClickRow = r;
    } else if(toggle){
      togglePill(rightEdge - 64.0f, y + 1.0f, pillOn || (val[0] == 'O' && val[1] == 'N'));
      if(hovRow && clickNow) uiClickRow = r;
    } else if(isKey){
      keyCell(rightEdge - 90.0f, y, 90.0f, val, rebindAction == r);
      if(hovRow && clickNow) uiClickRow = r;
    } else {
      ui.textTracked(rightEdge - ui.trackedWidth(val, PXS(11.0f), 1.0f), y + 3.0f, val, PXS(11.0f), 1.0f, 0.847f, 0.784f, 0.714f);
      if(hovRow && clickNow) uiClickRow = r;
    }
  }
  // resolution: a list of the six modes, opened on the resolution row
  if(setTab == 0 && setRow == 8){
    float lw = 268.0f, lh = (float)RES_COUNT * 30.0f + 34.0f;
    float lx = px + pw + 14.0f, ly = py + 96.0f + 8.0f * rowH0;      // beside the panel, on its row
    if(lx + lw > W - 8.0f) lx = px - lw - 14.0f;                       // or on the other side
    if(ly + lh > H - 8.0f) ly = H - 8.0f - lh;
    ui.quad(lx - 4, ly - 4, lw + 8, lh + 8, 0, 0, 0, 0.55f);
    ui.quad(lx, ly, lw, lh, 0.055f, 0.063f, 0.078f, 0.98f);
    ui.frame(lx, ly, lw, lh, 1.0f, AMB_R, AMB_G, AMB_B, 0.85f);
#ifdef MAZE_GLES2
    ui.textTracked(lx + 14, ly + 9, "RESOLUTION - TAP ONE, THEN APPLY", PXS(9.0f), 1.8f, 0.62f, 0.58f, 0.55f);
#else
    ui.textTracked(lx + 14, ly + 9, "RESOLUTION - CLICK ONE, THEN APPLY", PXS(9.0f), 1.8f, 0.62f, 0.58f, 0.55f);
#endif
    for(int i = 0; i < RES_COUNT; i++){
      float ry = ly + 30.0f + (float)i * 30.0f;
      bool hov = hit(lx + 4, ry, lw - 8, 28.0f);
      bool on = (i == pend.resIdx);
      if(hov) ui.quad(lx + 4, ry, lw - 8, 28.0f, AMB_R, AMB_G, AMB_B, 0.16f);
      if(on) ui.quad(lx + 4, ry, 3.0f, 28.0f, AMB_R, AMB_G, AMB_B, 1.0f);
      ui.textTracked(lx + 16, ry + 8, RES_MODES[i].label, PXS(11.0f), 1.4f,
                     on ? 0.95f : 0.72f, on ? 0.90f : 0.68f, on ? 0.84f : 0.62f);
      if(hov && clickNow) pend.resIdx = i;
    }
  }
  // .panelFoot
  ui.quad(px + 1, py + ph - 56, pw - 2, 1, 0.165f, 0.141f, 0.165f, 1.0f);
  if(setupMode){
    ui.textTracked(px + 22.0f, py + ph - 34.0f, "YOU CAN ALWAYS CHANGE THESE IN SETTINGS", PXS(8.5f), 1.2f, 0.412f, 0.459f, 0.494f);
    if(btn3(px + pw - 190.0f, py + ph - 44.0f, 168, "SKIP", "", 2, false)) setupFinish(false);
    if(btn3(px + pw - 372.0f, py + ph - 44.0f, 168, "CONFIRM", "", 1, false)) setupNext();
  } else {
#ifdef MAZE_GLES2
    const float fbtn = MENU_BTN_H - 8.0f, fy2 = py + ph - fbtn - 10.0f;
#else
    const float fbtn = 46.0f, fy2 = py + ph - 44.0f;
#endif
    if(btn3(px + pw - 240.0f, fy2, 100, "BACK", "", 2, false, fbtn)){ pend = st; state = settingsReturn; }
    if(btn3(px + pw - 350.0f, fy2, 100, "RESET", "", 2, false, fbtn)){ pend.defaults(); }
    if(btn3(px + pw - 460.0f, fy2, 100, "APPLY", "", 1, false, fbtn)) applySettings();
  }
  if(applyFlash > 0.0f){
    applyFlash -= clampf((float)p->dt, 0.0f, 0.1f);
    ui.textTracked(px + 22.0f, py + ph - 36.0f, "APPLIED", PXS(10.5f), 2.4f, AMB_R, AMB_G, AMB_B);
  }
  ui.flush(p->width, p->height);
}

#ifdef MAZE_GLES2
// ---------------------------------------------------------------- the layout editor
// Every control can be moved and resized here. The editor draws in real pixels at scale 1, the same
// space a finger reports, and it writes the one table the platform hit-tests, so what he places is
// exactly what answers his thumb.
struct EdRect { float x, y, w, h; };
static const int ED_DONE = 0, ED_RESET = 1, ED_CANCEL = 2, ED_READ = 3, ED_PLUS = 4, ED_MINUS = 5;

// The bar stops short of the right edge on purpose: the pause button ships in that corner, and a bar
// over it would both hide it and swallow the tap that picks it up.
static float edBarX0(float W){ return 0.015f * W; }
static float edBarX1(float W){ return 0.870f * W; }

static void edRects(float W, float H, EdRect* r, float& stripH){
  float bh = 0.115f * H * 0.55f;
  if(bh > W * 0.080f) bh = W * 0.080f;      // a narrow screen sizes the bar, not the height
  if(bh < 26.0f) bh = 26.0f;
  stripH = bh / 0.55f;
  float by = (stripH - bh) * 0.5f;
  const float x0 = edBarX0(W), x1 = edBarX1(W);
  float gap = bh * 0.26f, rw = bh * 2.2f;
  float cluster = bh * 2.0f + rw + 2.0f * gap;
  float bw = (x1 - x0 - cluster - 4.0f * gap) / 3.0f;
  if(bw > bh * 2.4f) bw = bh * 2.4f;
  float x = x0;
  r[ED_DONE]   = { x, by, bw, bh }; x += bw + gap;
  r[ED_RESET]  = { x, by, bw, bh }; x += bw + gap;
  r[ED_CANCEL] = { x, by, bw, bh };
  r[ED_PLUS]  = { x1 - bh, by, bh, bh };
  r[ED_READ]  = { r[ED_PLUS].x - rw - gap, by, rw, bh };
  r[ED_MINUS] = { r[ED_READ].x - bh - gap, by, bh, bh };
}

// nothing may be dropped on top of a bar button: the bar answers first, so a control under it could
// never be picked up again
static bool edOnBarButton(float W, float H, float x, float y){
  EdRect r[6]; float stripH = 0.0f;
  edRects(W, H, r, stripH);
  for(int i = 0; i < 6; i++){
    if(x >= r[i].x - 6.0f && x <= r[i].x + r[i].w + 6.0f && y >= r[i].y - 6.0f && y <= r[i].y + r[i].h + 6.0f) return true;
  }
  return false;
}

static bool edIn(const EdRect& r, float x, float y){
  return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

void Game::openLayoutEditor(){
  const mobileui::Layout& L = mobileui::live();
  for(int i = 0; i < mobileui::slotCount; i++){
    edEntry[i * 3 + 0] = L.x[i]; edEntry[i * 3 + 1] = L.y[i]; edEntry[i * 3 + 2] = L.r[i];
  }
  edSel = -1; edDrag = false; edDown = false; edFlash = 0.0f; edMsg[0] = 0;
  mazeGameLog("layout: editor open");
  state = 23;
}

// the pause button is the only way out of a run: if a layout puts it on top of another control, it
// goes back to where it ships, because otherwise he can start a run and not be able to stop it
void Game::fixPauseOverlap(){
  mobileui::Layout& L = mobileui::live();
  const float W = (float)p->width, H = (float)p->height;
  int pp = mobileui::slotOfAction(mobileui::A_PAUSE);
  if(pp < 0) return;
  bool bad = false;
  for(int i = 0; i < mobileui::slotCount && !bad; i++){
    if(i == pp) continue;
    float dx = (L.x[pp] - L.x[i]) * W, dy = (L.y[pp] - L.y[i]) * H;
    float rr = (L.r[pp] + L.r[i]) * std::min(W, H);
    if(dx * dx + dy * dy < rr * rr) bad = true;
  }
  if(bad){
    L.x[pp] = mobileui::buttons[pp - 1].x; L.y[pp] = mobileui::buttons[pp - 1].y;
    mazeGameLog("layout: pause was covering another control, put back to its default");
  }
}

void Game::layoutEditorInput(){
  const float W = (float)p->width, H = (float)p->height;
  mobileui::Layout& L = mobileui::live();
  const float mx = (float)p->in.mx, my = (float)p->in.my;
  const bool down = p->in.mouse[0];              // on the glass a finger is the left mouse button
  const bool fresh = down && !edDown;
  edDown = down;
  if(edFlash > 0.0f) edFlash -= clampf((float)p->dt, 0.0f, 0.1f);

  EdRect r[6]; float stripH = 0.0f;
  edRects(W, H, r, stripH);

  // the phone's back key leaves the same way DONE does, so there is always a way out
  if(p->in.pressed[KEY_ESC]){
    st.fromLive(); st.clampAll(); saveCfg(); pend = st; settingsInit = false;
    mazeGameLog("layout: back key, saved");
    state = 6; edSel = -1; edDrag = false; return;
  }

  if(fresh){
    if(edIn(r[ED_DONE], mx, my)){
      st.fromLive(); st.clampAll(); saveCfg(); pend = st; settingsInit = false;
      mazeGameLog("layout: done, saved");
      state = 6; edSel = -1; edDrag = false; return;
    }
    if(edIn(r[ED_RESET], mx, my)){
      L = mobileui::defaultLayout();
      snprintf(edMsg, sizeof edMsg, "EVERY BUTTON IS BACK WHERE IT SHIPS");
      edFlash = 2.6f;
      mazeGameLog("layout: reset to defaults");
      return;
    }
    if(edIn(r[ED_CANCEL], mx, my)){
      for(int i = 0; i < mobileui::slotCount; i++){
        L.x[i] = edEntry[i * 3 + 0]; L.y[i] = edEntry[i * 3 + 1]; L.r[i] = edEntry[i * 3 + 2];
      }
      mazeGameLog("layout: cancelled");
      state = 6; edSel = -1; edDrag = false; return;
    }
    if(edIn(r[ED_PLUS], mx, my) || edIn(r[ED_MINUS], mx, my)){
      if(edSel < 0){ snprintf(edMsg, sizeof edMsg, "TAP A BUTTON FIRST, THEN SIZE IT"); edFlash = 2.2f; return; }
      float k = edIn(r[ED_PLUS], mx, my) ? 1.12f : (1.0f / 1.12f);
      float nr = L.r[edSel] * k;
      if(nr < mobileui::minRFor(edSel)) nr = mobileui::minRFor(edSel);
      if(nr > mobileui::maxRFor(edSel)) nr = mobileui::maxRFor(edSel);
      L.r[edSel] = nr;
      mazeGameLog("layout: slot %d size %.3f", edSel, nr);
      return;
    }
    // pick up whatever is under the finger, smallest first, the same rule play uses
    int pick = -1; float bestR = 1e9f;
    for(int i = 0; i < mobileui::slotCount; i++){
      float dx = mx - L.x[i] * W, dy = my - L.y[i] * H, rr = L.r[i] * std::min(W, H);
      if(dx * dx + dy * dy <= rr * rr && rr < bestR){ pick = i; bestR = rr; }
    }
    edSel = pick;
    if(pick >= 0){
      edDrag = true;
      edDX = mx - L.x[pick] * W;
      edDY = my - L.y[pick] * H;
      mazeGameLog("layout: picked slot %d", pick);
    } else {
      edDrag = false;
    }
    return;
  }

  if(down && edDrag && edSel >= 0){
    float nx = (mx - edDX) / W, ny = (my - edDY) / H;
    if(nx < mobileui::keepX0) nx = mobileui::keepX0;
    if(nx > mobileui::keepX1) nx = mobileui::keepX1;
    if(ny < mobileui::keepY0) ny = mobileui::keepY0;
    if(ny > mobileui::keepY1) ny = mobileui::keepY1;
    if(edOnBarButton(W, H, nx * W, ny * H)){
      snprintf(edMsg, sizeof edMsg, "THAT IS UNDER THE BUTTON BAR");
      edFlash = 1.2f;
      return;
    }
    int pp = mobileui::slotOfAction(mobileui::A_PAUSE);
    if(edSel == pp){
      // the pause button may not sit on another control: it is the only way out of a run
      bool clash = false;
      for(int i = 0; i < mobileui::slotCount && !clash; i++){
        if(i == pp) continue;
        float dx = (nx - L.x[i]) * W, dy = (ny - L.y[i]) * H, rr = (L.r[pp] + L.r[i]) * std::min(W, H);
        if(dx * dx + dy * dy < rr * rr) clash = true;
      }
      if(clash){
        snprintf(edMsg, sizeof edMsg, "PAUSE CANNOT SIT ON ANOTHER BUTTON");
        edFlash = 1.2f;
        return;
      }
    }
    L.x[edSel] = nx; L.y[edSel] = ny;
  }
  if(!down) edDrag = false;
}

void Game::drawLayoutEditor(){
  const float W = (float)p->width, H = (float)p->height;
  const float uis = uiScaleNow();
  ui.setScale(1.0f);
  screenBg(W, H, 1.0f);

  // the controls, exactly as they sit in play
  drawTouchControls(W, H, uis);

  const mobileui::Layout& L = mobileui::live();
  // a frame on every control so it reads as something he can pick up
  for(int i = 0; i < mobileui::slotCount; i++){
    float cx = L.x[i] * W, cy = L.y[i] * H, rr = L.r[i] * std::min(W, H);
    bool sel = (i == edSel);
    float th = sel ? 3.0f : 1.0f;
    float a = sel ? 0.95f : 0.22f;
    if(sel){
      ui.frame(cx - rr - 4, cy - rr - 4, 2 * rr + 8, 2 * rr + 8, 1.5f, AMB_R, AMB_G, AMB_B, 0.55f);
      ui.frame(cx - rr - 8, cy - rr - 8, 2 * rr + 16, 2 * rr + 16, 1.0f, AMB_R, AMB_G, AMB_B, 0.22f);
    }
    ui.frame(cx - rr, cy - rr, 2 * rr, 2 * rr, th, 1.0f, 1.0f, 1.0f, a);
  }

  // the strip: drawn last, hit first, so a control can never be dropped over the way out
  EdRect r[6]; float stripH = 0.0f;
  edRects(W, H, r, stripH);
  const float barX0 = edBarX0(W), barX1 = edBarX1(W);
  ui.quad(barX0 - 8.0f, 0, barX1 - barX0 + 16.0f, stripH, 0.020f, 0.024f, 0.032f, 0.90f);
  ui.quad(barX0 - 8.0f, stripH - 1.0f, barX1 - barX0 + 16.0f, 1.0f, AMB_R, AMB_G, AMB_B, 0.55f);

  const float mx = (float)p->in.mx, my = (float)p->in.my;
  auto edBtn = [&](const EdRect& rr, const char* label, int style, bool on){
    bool hov = edIn(rr, mx, my);
    float rad = rr.h * 0.42f;
    auto rrect = [&](float x, float y, float w, float h, float r2, float cr, float cg, float cb, float ca){
      if(r2 > h * 0.5f) r2 = h * 0.5f;
      ui.quad(x + r2, y, w - 2 * r2, h, cr, cg, cb, ca);
      ui.quad(x, y + r2, r2, h - 2 * r2, cr, cg, cb, ca);
      ui.quad(x + w - r2, y + r2, r2, h - 2 * r2, cr, cg, cb, ca);
      ui.disc(x + r2, y + r2, r2, cr, cg, cb, ca, 12);
      ui.disc(x + w - r2, y + r2, r2, cr, cg, cb, ca, 12);
      ui.disc(x + r2, y + h - r2, r2, cr, cg, cb, ca, 12);
      ui.disc(x + w - r2, y + h - r2, r2, cr, cg, cb, ca, 12);
    };
    if(style == 1){        // the one that finishes the job: amber, filled
      rrect(rr.x, rr.y, rr.w, rr.h, rad, AMB_R, AMB_G, AMB_B, on ? 0.30f : 0.22f);
      ui.frame(rr.x, rr.y, rr.w, rr.h, 1.5f, AMB_R, AMB_G, AMB_B, on ? 1.0f : 0.85f);
    } else {
      rrect(rr.x, rr.y, rr.w, rr.h, rad, 0.10f, 0.12f, 0.15f, on ? 0.95f : 0.75f);
      ui.frame(rr.x, rr.y, rr.w, rr.h, 1.0f, 0.28f, 0.32f, 0.38f, 0.9f);
    }
    ui.textTrackedCentered(rr.x + rr.w * 0.5f, rr.y + rr.h * 0.5f - rr.h * 0.20f, label, PXS(rr.h * 0.40f), 1.2f,
                           style == 1 ? 1.00f : 0.86f, style == 1 ? 0.95f : 0.90f, style == 1 ? 0.86f : 0.96f);
  };
  edBtn(r[ED_DONE], "DONE", 1, edIn(r[ED_DONE], mx, my));
  edBtn(r[ED_RESET], "RESET", 0, edIn(r[ED_RESET], mx, my));
  edBtn(r[ED_CANCEL], "CANCEL", 0, edIn(r[ED_CANCEL], mx, my));
  edBtn(r[ED_MINUS], "-", 0, edIn(r[ED_MINUS], mx, my));
  edBtn(r[ED_PLUS], "+", 0, edIn(r[ED_PLUS], mx, my));

  // what is selected, and how big it is now
  char read[48];
  if(edSel >= 0){
    const char* nm = (edSel == 0) ? "MOVE" : mobileui::buttons[edSel - 1].label;
    float def = (edSel == 0) ? mobileui::stick.r : mobileui::buttons[edSel - 1].r;
    snprintf(read, sizeof read, "%s %d%%", nm, (int)(L.r[edSel] / def * 100.0f + 0.5f));
  } else snprintf(read, sizeof read, "SIZE");
  ui.textTrackedCentered(r[ED_READ].x + r[ED_READ].w * 0.5f, r[ED_READ].y + r[ED_READ].h * 0.5f - r[ED_READ].h * 0.22f,
                        read, PXS(r[ED_READ].h * 0.40f), 1.0f, 0.88f, 0.84f, 0.78f);

  // one line of help, and the flash when a drop is refused
  const char* help = (edSel < 0) ? "TAP A BUTTON TO PICK IT UP" : "DRAG IT WHERE YOU WANT IT. - AND + CHANGE ITS SIZE.";
  const float hs = r[ED_DONE].h * 0.34f;
  ui.textTracked(12.0f, stripH + 8.0f, help, PXS(hs), 1.6f, 0.72f, 0.68f, 0.62f);
  if(edFlash > 0.0f){
    float a = clampf(edFlash, 0.0f, 1.0f);
    ui.textTracked(12.0f, stripH + 8.0f + hs * 1.5f, edMsg, PXS(hs), 1.6f, 1.0f, 0.42f, 0.32f * a + 0.2f);
  }
  ui.setScale(uis);
}
#endif

// is anything listening on this PC's own port? A tunnel that answers 502 is usually a host that never
// bound, and that is worth one line in the log instead of a guess.
static bool netLocalListening(int port){
  if(port <= 0) return false;
  if(!netInit()) return false;
  net_sock fd = socket(NET_AF_INET, NET_SOCK_STREAM, 0);
  if(fd == NET_BAD) return false;
  NetAddr a; netFillAddr(a, 0x7F000001u, port);        // 127.0.0.1
  netSetNonBlocking(fd);
  bool ok = false;
  if(::connect(fd, NET_CAST_ADDR(&a), (int)sizeof a) == 0) ok = true;
  else if(netWouldBlock()){
    for(int i = 0; i < 30 && !ok; i++){
      bool bad = false;
      if(netWritable(fd, bad)){ ok = !bad; break; }
      struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 10000000;
      nanosleep(&ts, nullptr);
    }
  }
  netCloseSock(fd);
  return ok;
}

// the listening check only proves a socket is bound. This asks the game's own server the same question
// cloudflared's edge asks it - a WebSocket upgrade over plain TCP - so a 502 can be pinned on the tunnel
// or on the game. Returns false when nothing answered at all.
static bool netLocalProbe(int port, int& code, std::string& line){
  code = 0; line = "-";
  if(port <= 0) return false;
  if(!netInit()) return false;
  net_sock fd = socket(NET_AF_INET, NET_SOCK_STREAM, 0);
  if(fd == NET_BAD) return false;
  NetAddr a; netFillAddr(a, 0x7F000001u, port);        // 127.0.0.1, the address cloudflared is given
  netSetNonBlocking(fd);
  bool ok = false;
  if(::connect(fd, NET_CAST_ADDR(&a), (int)sizeof a) == 0) ok = true;
  else if(netWouldBlock()){
    for(int i = 0; i < 30 && !ok; i++){
      bool bad = false;
      if(netWritable(fd, bad)){ ok = !bad; break; }
      struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 10000000;
      nanosleep(&ts, nullptr);
    }
  }
  if(!ok){ netCloseSock(fd); return false; }
  const char* req = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
  ::send(fd, req, (int)strlen(req), 0);
  std::string r;
  for(int i = 0; i < 30; i++){
    if(r.find("\r\n") != std::string::npos) break;
    if(!netReadable(fd, 100000)) break;
    char buf[512];
    int n = (int)recv(fd, buf, (int)sizeof buf, 0);
    if(n <= 0) break;
    r.append(buf, (size_t)n);
  }
  netCloseSock(fd);
  if(r.empty()) return false;
  size_t e = r.find("\r\n");
  line = r.substr(0, e == std::string::npos ? r.size() : e);
  if(r.compare(0, 5, "HTTP/") == 0){
    size_t sp = r.find(' ');
    if(sp != std::string::npos) code = std::atoi(r.c_str() + sp + 1);
  }
  return true;
}

int gameRun(Platform* p, int argc, char** argv){
  Game g;
  g.init(p);
  std::string shot;
  double netWalkSecs = 0.0;        // --net-walk: how long the scripted walk runs in a session test
  int netPoke = -1;                // --net-poke: on the host, search this drawer mid-session (shared-state test)
  bool netUseTest = false;         // --net-use-test: the client asks the host to search a drawer near it
  int netPlace = -1;               // --net-place: test hook, put the joining body beside this drawer
  bool netStageTest = false;       // --net-stage-test: host-side hook, walk the joining body through the test spots
  bool netCatchTest = false;       // --net-catch-test: host-side hook, stand the joining body in front of a hunter
  bool netEffectTest = false;      // --net-effect-test: the client uses the flash and the bottle
  bool netWinTest = false;         // --net-win-test: host-side hook, end the run as won
  float netNearHunter = -1.0f;     // --net-near-hunter DIST: test hook, stand the joining body that far from hunter 0
  int frames = 0;
  bool autorun = false, nearKey = false, atVent = false, wantPause = false, lookDown = false, diffScreen = false, nearMon = false, dangerShot = false;
  bool flashShot = false, verifyFlash = false; float flashAt = 0.30f;
  bool settingsShot = false, modesShot = false, winShot = false, loseShot = false, verifyPreview = false, verifyStage3 = false;
  int presetShot = -1;
  bool controlsShot = false;
  bool edLayoutShot = false; int edSelShot = -1; bool layoutCustom = false;
  int updPanelShot = -1;
  bool crouchHold = false, canShot = false, verifyStage4 = false, inVent = false, encounterShot = false, batteryShot = false;
  bool verifyFurniture = false, underBedShot = false, verifyBed = false, toastShot = false;
  bool verifyZoom = false, verifyUse = false, verifyPack = false;
  int faceItemShot = -1;
  bool verifyStage5 = false, noteShot = false, mapShot = false, invShot = false, aaShot = false;
  bool verifyKeys = false, verifyBob = false, verifyPeek = false, verifyPeekEye = false, verifyPeekNear = false, peekShotOn = false;
  bool verifyApply = false;
  bool verifyDoor = false, behindKeyShot = false;
  bool verifyHunters = false, verifySearch = false, verifyAudio = false, verifyLight = false, torchOffShot = false;
  int fxAll = -1, fxSolo = -1;
  std::string audioOut = "/tmp/hunter_audio.wav";
  int diffOverride = -1;
  float insertShot = -1.0f;
  uint32_t seedOverride = 0;
  bool verifySeed = false;
  double netSessionSecs = 0.0;
  std::string netRoom = "";
  int netHostPort = 0, netbenchFrames = 0, touchAction = -1;
  bool netAny = false;            // --net-any: bind every interface, for a two-machine test on one WiFi      // step 1: transport only, no replication yet
  std::string netConnectTo = "";
  std::string netCaFile = "";      // extra CA file (--net-ca): adds trust, never removes it
  bool netSelftest = false;        // --net-selftest URL: connect, report, one verdict line
  bool netShotRemote = false;      // --net-shot-remote: host-only, stand player 1 beside the camera for a photo
  bool netNoDevice = false;        // --no-device: photo hook, keep the handheld closed so the friend is unobstructed
  int netCheckPort = 0;            // --net-check-port N: the local host's port, probed by the selftest
  static NetServer netSrv;                      // one listener for the life of the process
  static bool netOn = false;
  static unsigned long long netMsgsIn = 0, netBytesIn = 0;
  static NetClient netCli;
  float peekShotLean = 0.0f; bool haveSeed = false;
  bool standSet = false; float standX = 0, standZ = 0, standYaw = 0;
  const char* dumpSteps = nullptr;
  const char* dumpCues = nullptr;
  const char* dumpRingPath = nullptr;
  bool verifyTimer = false;
  bool verifyPresetArrows = false;
  bool verifyCutscene = false;
  float cutsceneAt = -1.0f;
  bool mouseAt = false, clickAt = false; float mousePX = 0, mousePY = 0;
  bool atNoteShot = false, atDoorShot = false, doorOpenShot = false;
  bool verifyInteract = false, verifyMap = false, verifyHunter = false, calmShot = false, mazeStatsShot = false;
  bool click2At = false; float click2PX = 0, click2PY = 0;
  float uiScaleOverride = -1.0f, devScaleOverride = -1.0f;
  int settingsTab = 0, settingsRow = 0, pauseSelOverride = -1, endSelOverride = -1; float scaleOverride = -1.0f;
  int transA = -1, transB = -1; float transP = 0.0f, uiTimeOverride = -1.0f; bool holdShot = false;
  int rebindShot = -1, tabSlide = -1, benchFrames = 0;   // the first-run setup wizard is gone; its debug flag went with it
  float battSizeOverride = -1.0f;
  for(int i = 1; i < argc; i++){
    if(!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
    else if(!strcmp(argv[i], "--net-walk") && i + 1 < argc) netWalkSecs = atof(argv[++i]);
    else if(!strcmp(argv[i], "--net-poke") && i + 1 < argc) netPoke = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--net-use-test")) netUseTest = true;
    else if(!strcmp(argv[i], "--net-place") && i + 1 < argc) netPlace = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--net-stage-test")) netStageTest = true;
    else if(!strcmp(argv[i], "--net-catch-test")) netCatchTest = true;
    else if(!strcmp(argv[i], "--net-effect-test")) netEffectTest = true;
    else if(!strcmp(argv[i], "--net-win-test")) netWinTest = true;
    else if(!strcmp(argv[i], "--net-near-hunter") && i + 1 < argc) netNearHunter = (float)atof(argv[++i]);
#ifndef MAZE_NO_TEST_HOOKS
    // photo hooks: never compiled into a shipped build (see -DMAZE_NO_TEST_HOOKS in the release build)
    else if(!strcmp(argv[i], "--net-shot-remote")) netShotRemote = true;
    else if(!strcmp(argv[i], "--no-device")) netNoDevice = true;
    else if(!strcmp(argv[i], "--hud-off")) g_hudOff = true;
    else if(!strcmp(argv[i], "--net-dark")) g_darkShot = true;
    else if(!strcmp(argv[i], "--net-walk-phase") && i + 1 < argc) g_walkPhase = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--yaw-deg") && i + 1 < argc) g_photoYaw = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--remote-away")) g_remoteAway = true;
    else if(!strcmp(argv[i], "--my-name") && i + 1 < argc) g_nameOverride = argv[++i];
    else if(!strcmp(argv[i], "--hunter-shot")) g_hunterShot = true;
    else if(!strcmp(argv[i], "--tunnel-test") && i + 1 < argc) g_tunnelTest = argv[++i];
    else if(!strcmp(argv[i], "--online-screen") && i + 1 < argc) g_onlineScreen = argv[++i];
    else if(!strcmp(argv[i], "--type-text") && i + 1 < argc) g_typeText = argv[++i];
    else if(!strcmp(argv[i], "--online-auto")) g_onlineAuto = true;
    else if(!strcmp(argv[i], "--tunnel-wait")) g_tunnelWait = true;
    else if(!strcmp(argv[i], "--join-wait")) g_joinWait = true;
    else if(!strcmp(argv[i], "--auto-delay") && i + 1 < argc) g_autoDelay = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--serve-now")) g_serveNow = true;
    else if(!strcmp(argv[i], "--friend-dist") && i + 1 < argc) g_friendDist = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--walk-secs") && i + 1 < argc) g_walkSecs = (float)atof(argv[++i]);
#endif
    else if(!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--diff") && i + 1 < argc){ g.diffSel = atoi(argv[++i]); diffOverride = g.diffSel; }
    else if(!strcmp(argv[i], "--run")) autorun = true;
    else if(!strcmp(argv[i], "--near-key")) nearKey = true;
    else if(!strcmp(argv[i], "--at-vent")) atVent = true;
    else if(!strcmp(argv[i], "--pause")) wantPause = true;
    else if(!strcmp(argv[i], "--look-down")) lookDown = true;
    else if(!strcmp(argv[i], "--diff-screen")) diffScreen = true;
    else if(!strcmp(argv[i], "--trans") && i + 3 < argc){ transA = atoi(argv[++i]); transB = atoi(argv[++i]); transP = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--hold")) holdShot = true;
    else if(!strcmp(argv[i], "--bench") && i + 1 < argc) benchFrames = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--no-fade")){ g.fadeT = 0.0f; g.loadT = 0.0f; }
    else if(!strcmp(argv[i], "--shine") && i + 1 < argc) g.shinePhaseOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--rebind") && i + 1 < argc) rebindShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--tab-slide") && i + 1 < argc) tabSlide = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--ui-time") && i + 1 < argc) uiTimeOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--near-monster")) nearMon = true;
    else if(!strcmp(argv[i], "--danger-shot")) dangerShot = true;
    else if(!strcmp(argv[i], "--flash-shot")) flashShot = true;
    else if(!strcmp(argv[i], "--flash-at")) flashAt = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--verify-flash")) verifyFlash = true;
    else if(!strcmp(argv[i], "--noise-level") && i + 1 < argc) g_shotNoise = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--batt-level") && i + 1 < argc) g_shotBattery = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--batt-size") && i + 1 < argc) battSizeOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--settings")) settingsShot = true;
    else if(!strcmp(argv[i], "--preset") && i + 1 < argc) presetShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--settings-tab") && i + 1 < argc) settingsTab = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--settings-row") && i + 1 < argc) settingsRow = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--scale") && i + 1 < argc) scaleOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--ui-scale") && i + 1 < argc) uiScaleOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--dev-size") && i + 1 < argc) devScaleOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--dev-anim") && i + 1 < argc) devAnimHold = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--at-room") && i + 1 < argc) atRoomShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--at-item") && i + 1 < argc) atItemShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--item-kind") && i + 1 < argc) atItemKind = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--item-card") && i + 1 < argc) g_itemCard = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--verify-pick")) verifyPick = 1;
    else if(!strcmp(argv[i], "--give") && i + 1 < argc) giveItem = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--zoom") && i + 1 < argc) zoomHold = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--aa")) aaShot = true;
    else if(!strcmp(argv[i], "--dump-steps") && i + 1 < argc) dumpSteps = argv[++i];
    else if(!strcmp(argv[i], "--dump-cues") && i + 1 < argc) dumpCues = argv[++i];
    else if(!strcmp(argv[i], "--dump-ring") && i + 1 < argc) dumpRingPath = argv[++i];
    else if(!strcmp(argv[i], "--verify-timer")) verifyTimer = true;
    else if(!strcmp(argv[i], "--verify-preset-arrows")) verifyPresetArrows = true;
    else if(!strcmp(argv[i], "--verify-cutscene")) verifyCutscene = true;
    else if(!strcmp(argv[i], "--cutscene-at") && i + 1 < argc) cutsceneAt = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--mouse") && i + 2 < argc){ mouseAt = true; mousePX = (float)atof(argv[++i]); mousePY = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--click")) clickAt = true;
    else if(!strcmp(argv[i], "--click2") && i + 2 < argc){ click2At = true; click2PX = (float)atof(argv[++i]); click2PY = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--touch-action") && i + 1 < argc) touchAction = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--verify-interact")) verifyInteract = true;
    else if(!strcmp(argv[i], "--verify-map")) verifyMap = true;
    else if(!strcmp(argv[i], "--verify-hunter")) verifyHunter = true;
    else if(!strcmp(argv[i], "--hunter-calm")){ calmShot = true; g_calmShot = true; }
    else if(!strcmp(argv[i], "--maze-stats")) mazeStatsShot = true;
    else if(!strcmp(argv[i], "--tune") && i + 3 < argc){
      BRAID_P = (float)atof(argv[++i]); STUB_P = (float)atof(argv[++i]); SIDE_P = (float)atof(argv[++i]);
    }
    else if(!strcmp(argv[i], "--seed") && i + 1 < argc) seedOverride = (uint32_t)strtoul(argv[++i], nullptr, 10);
    else if(!strcmp(argv[i], "--verify-seed")) verifySeed = true;
    else if(!strcmp(argv[i], "--room") && i + 1 < argc) netRoom = argv[++i];
    else if(!strcmp(argv[i], "--net-session") && i + 1 < argc) netSessionSecs = atof(argv[++i]);
    else if(!strcmp(argv[i], "--net-host") && i + 1 < argc) netHostPort = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--net-any")) netAny = true;
    else if(!strcmp(argv[i], "--net-connect") && i + 1 < argc) netConnectTo = argv[++i];
    else if(!strcmp(argv[i], "--net-ca") && i + 1 < argc) netCaFile = argv[++i];
    else if(!strcmp(argv[i], "--net-selftest") && i + 1 < argc){ netConnectTo = argv[++i]; netSelftest = true; }
    else if(!strcmp(argv[i], "--net-check-port") && i + 1 < argc) netCheckPort = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--netbench") && i + 1 < argc) netbenchFrames = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--modes")) modesShot = true;
    else if(!strcmp(argv[i], "--controls")) controlsShot = true;
    else if(!strcmp(argv[i], "--edit-layout")) edLayoutShot = true;
    else if(!strcmp(argv[i], "--upd-panel") && i + 1 < argc) updPanelShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--edit-select") && i + 1 < argc) edSelShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--layout-custom")) layoutCustom = true;
    else if(!strcmp(argv[i], "--verify-preview")) verifyPreview = true;
    else if(!strcmp(argv[i], "--verify-stage3")) verifyStage3 = true;
    else if(!strcmp(argv[i], "--verify-stage4")) verifyStage4 = true;
    else if(!strcmp(argv[i], "--verify-furniture")) verifyFurniture = true;
    else if(!strcmp(argv[i], "--under-bed")) underBedShot = true;
    else if(!strcmp(argv[i], "--toast-test")) toastShot = true;
    else if(!strcmp(argv[i], "--verify-zoom")) verifyZoom = true;
    else if(!strcmp(argv[i], "--verify-use")) verifyUse = true;
    else if(!strcmp(argv[i], "--verify-pack")) verifyPack = true;
    else if(!strcmp(argv[i], "--face-item") && i + 1 < argc) faceItemShot = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--verify-bed")) verifyBed = true;
    else if(!strcmp(argv[i], "--verify-stage5")) verifyStage5 = true;
    else if(!strcmp(argv[i], "--note")) noteShot = true;
    else if(!strcmp(argv[i], "--at-note")) atNoteShot = true;
    else if(!strcmp(argv[i], "--at-door")) atDoorShot = true;
    else if(!strcmp(argv[i], "--door-open")) doorOpenShot = true;
#ifndef MAZE_NO_TEST_HOOKS
    else if(!strcmp(argv[i], "--map")){ mapShot = true; g_forceMap = true; }
#else
    else if(!strcmp(argv[i], "--map")) mapShot = true;
#endif
    else if(!strcmp(argv[i], "--inv")) invShot = true;
    else if(!strcmp(argv[i], "--verify-keys")) verifyKeys = true;
    else if(!strcmp(argv[i], "--verify-bob")) verifyBob = true;
    else if(!strcmp(argv[i], "--verify-peek")) verifyPeek = true;
    else if(!strcmp(argv[i], "--verify-peek-eye")) verifyPeekEye = true;
    else if(!strcmp(argv[i], "--verify-peek-near")) verifyPeekNear = true;
    else if(!strcmp(argv[i], "--verify-apply")) verifyApply = true;
    else if(!strcmp(argv[i], "--peek-shot") && i + 1 < argc){ peekShotOn = true; peekShotLean = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--stand") && i + 3 < argc){ standSet = true; standX = (float)atof(argv[++i]); standZ = (float)atof(argv[++i]); standYaw = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--verify-door")) verifyDoor = true;
    else if(!strcmp(argv[i], "--verify-hunters")) verifyHunters = true;
    else if(!strcmp(argv[i], "--verify-search")) verifySearch = true;
    else if(!strcmp(argv[i], "--verify-audio")) verifyAudio = true;
    else if(!strcmp(argv[i], "--verify-light")) verifyLight = true;
    else if(!strcmp(argv[i], "--torch-off")) torchOffShot = true;
    else if(!strcmp(argv[i], "--fx-all")) fxAll = 1;
    else if(!strcmp(argv[i], "--fx-none")) fxAll = 0;
    else if(!strcmp(argv[i], "--fx-solo") && i + 1 < argc) fxSolo = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--audio-out") && i + 1 < argc) audioOut = argv[++i];
    else if(!strcmp(argv[i], "--behind-key")) behindKeyShot = true;
    else if(!strcmp(argv[i], "--insert") && i + 1 < argc) insertShot = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--crouch")) crouchHold = true;
    else if(!strcmp(argv[i], "--in-vent")) inVent = true;
    else if(!strcmp(argv[i], "--encounter")) encounterShot = true;
    else if(!strcmp(argv[i], "--battery")) batteryShot = true;
    else if(!strcmp(argv[i], "--can")) canShot = true;
    else if(!strcmp(argv[i], "--win")) winShot = true;
    else if(!strcmp(argv[i], "--lose")) loseShot = true;
    else if(!strcmp(argv[i], "--pause-sel") && i + 1 < argc) pauseSelOverride = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--end-sel") && i + 1 < argc) endSelOverride = atoi(argv[++i]);
  }
  if(scaleOverride > 0.0f) g.st.scale = scaleOverride;
  if(uiScaleOverride > 0.0f) g.st.uiScale = uiScaleOverride;
  if(devScaleOverride > 0.0f){ g.st.devScale = devScaleOverride; g.st.clampAll(); }
  if(aaShot) g.st.aa = 1;
  if(seedOverride){ haveSeed = true; g.runSeed = seedOverride; g.buildWorld(seedOverride); }
  g_netSrv = &netSrv;
  g_netCli = &netCli;
  if(netHostPort > 0){
    if(netSrv.listen(netHostPort, netAny)){ netOn = true; fprintf(stderr, "net: listening on ws://%s:%d\n", netAny ? "0.0.0.0" : "127.0.0.1", netHostPort); }
    else fprintf(stderr, "net: could not listen on port %d\n", netHostPort);
    // The network step runs inside updateGame, which only runs while a run is being played. A host
    // sitting at the menu therefore accepts the connection, answers the handshake, and then does
    // nothing at all - no welcome, no snapshots. Start the run now instead of waiting for a keypress.
    if(!netSelftest && netConnectTo.empty() && netHostPort > 0){
      g.startRun(false);
      g.state = 1;
      g.pos = Vec3((g.maze.spawnX + 0.5f) * CELL, 1.62f, (g.maze.spawnZ + 0.5f) * CELL);
      fprintf(stderr, "net: hosting - the run starts now, so a joining player is not left at the menu\n");
      netSrvLog("host run started automatically (state=1) so a joining player is not left at the menu");
    }
  }
  if(netSelftest && netSessionSecs < 40.0) netSessionSecs = 40.0;   // long enough to outlast a slow DNS name
  if(!netConnectTo.empty()){
    NetUrl u;
    bool okUrl = netParseUrl(netConnectTo.c_str(), u);
    if(!netCaFile.empty()) netCli.extraCaFile = netCaFile;
    netCli.connectToUrl(netConnectTo.c_str());
    if(okUrl) fprintf(stderr, "net: connecting to %s://%s:%d%s\n", u.tls ? "wss" : "ws", u.host.c_str(), u.port, u.path.c_str());
    else fprintf(stderr, "net: connecting to %s\n", netConnectTo.c_str());
  }
  // a real session, not the test harness: the flags arm the game itself
  g.netIsHost = netOn;
  g.netIsClient = !netConnectTo.empty();
  g.netRoom = netRoom;
  if(dumpSteps){
    bool ok = g.audio.dumpFootsteps(dumpSteps);
    fprintf(stderr, "dump-steps: %s -> %s\n", ok ? "wrote" : "FAILED", dumpSteps);
    return 0;
  }
  if(verifyCutscene){
    g.intro.setAudio(&g.audio);
    bool okOpen = g.intro.open(g_assetRoot + "assets/");
    fprintf(stderr, "verify-cutscene: open=%d (%s) | %d frames %dx%d at %.0f fps = %.3f s | audio ready=%d length %.3f s\n",
            (int)okOpen, g.intro.why.c_str(), g.intro.frameCount, g.intro.fw, g.intro.fh, g.intro.fps,
            g.intro.length(), (int)g.audio.movieReady(), g.audio.movieLength());
    if(!okOpen) return 1;
    // play it through on the wall clock (no audio device here) and check every frame lands in order
    g.intro.start();
    int seen = 0, lastIdx = -1, outOfOrder = 0, firstFrame = -1;
    float t = 0.0f;
    // drive it the way the game does: update the clock, then draw the frame it asks for, paced to
    // real time at 60 fps so the decode worker has the same wall clock the player's machine gives it
    auto t0 = std::chrono::steady_clock::now();
    float nextDue = 0.0f;
    while(t < 22.0f && !g.intro.finished()){
      float dt = 1.0f / 60.0f;
      g.intro.update(dt);
      g.intro.draw(1280, 720);
      int idx = g.intro.indexFor(g.intro.clockNow());
      if(idx != lastIdx){
        if(lastIdx >= 0 && idx != lastIdx + 1) outOfOrder++;
        if(firstFrame < 0) firstFrame = idx;
        lastIdx = idx; seen++;
      }
      t += dt;
      nextDue += dt;
      double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      if(nextDue > (float)elapsed) std::this_thread::sleep_for(std::chrono::duration<double>((double)(nextDue - (float)elapsed)));
    }
    double realT = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    fprintf(stderr, "verify-cutscene: played %.2f s of cutscene in %.2f s of wall clock, clock frames %d of %d, first %d last %d, out of order %d | textures uploaded %d | decode avg %.1f ms max %.1f ms, upload avg %.2f ms max %.2f ms (budget %.0f ms a frame at %.0f fps), starved %d\n",
            t, realT, seen, g.intro.frameCount, firstFrame, lastIdx, outOfOrder, g.intro.shown,
            g.intro.decodeAvg(), g.intro.decodeMsMax,
            g.intro.uploadN ? (float)(g.intro.uploadMsSum / (double)g.intro.uploadN) : 0.0f, g.intro.uploadMsMax,
            1000.0f / g.intro.fps, g.intro.fps, g.intro.starved);
    // and the frame index the clock asks for at the cues the exporter named
    fprintf(stderr, "verify-cutscene: frame at 0.00s=%d, 4.20s=%d, 6.60s=%d, 13.25s=%d, 19.99s=%d\n",
            g.intro.indexFor(0.00f), g.intro.indexFor(4.20f), g.intro.indexFor(6.60f),
            g.intro.indexFor(13.25f), g.intro.indexFor(19.99f));
    // skip: 1.5 s in, any key must end it at once
    g.intro.close();
    g.intro.open(g_assetRoot + "assets/");
    g.intro.start();
    for(int i = 0; i < 90; i++) g.intro.update(1.0f / 60.0f);
    float atSkip = g.intro.clockNow();
    g.intro.skip();
    bool skippedDone = g.intro.finished();
    g.intro.close();
    // the audio: load it, run the same per-sample mixer the device callback runs, read the playhead
    bool aud = g.audio.movieLoad((g_assetRoot + "assets/cutscene/audio/intro.wav").c_str());
    g.audio.moviePlay();
    float rms = 0.0f, peak = 0.0f;
    g.audio.renderMovieTest(44100, 44100.0f, &rms, &peak);
    float pos1 = g.audio.movieTime();
    g.audio.renderMovieTest(44100, 44100.0f, &rms, &peak);
    float pos2 = g.audio.movieTime();
    g.audio.movieStop();
    fprintf(stderr, "verify-cutscene: skip at %.2f s -> finished=%d | audio loaded=%d length %.3f s, playhead %.3f s then %.3f s after one more second of mixing, rms %.3f peak %.3f\n",
            atSkip, (int)skippedDone, (int)aud, g.audio.movieLength(), pos1, pos2, rms, peak);
    return 0;
  }
  if(cutsceneAt >= 0.0f){
    g.intro.setAudio(&g.audio);
    if(!g.intro.open(g_assetRoot + "assets/")){ fprintf(stderr, "cutscene-shot: %s\n", g.intro.why.c_str()); return 1; }
    g.intro.start();
    g.state = 12;
    g.intro.showSingleFrame(cutsceneAt);
    fprintf(stderr, "cutscene-shot: held at %.2f s (frame %d)\n", cutsceneAt, g.intro.indexFor(cutsceneAt));
  }
  if(verifyPresetArrows){
    g.startRun(true);
    g.st.applyPreset(2); g.pend = g.st;
    g.state = 6; g.setTab = 0; g.setRow = 0; g.settingsInit = true;
    auto drawWithMouse = [&](float mx, float my, bool click){
      g.mouseX = mx; g.mouseY = my; g.clickNow = click;
      g.drawSettings();
      g.clickNow = false;
    };
    drawWithMouse(-100.0f, -100.0f, false);          // lay the row out, no pointer on it
    float lx = g.presetArrowC[0], ly = g.presetArrowC[1], rx = g.presetArrowC[2], ry = g.presetArrowC[3];
    int p0 = g.pend.preset;
    drawWithMouse(rx, ry, true);  int p1 = g.pend.preset;
    drawWithMouse(rx, ry, true);  int p2 = g.pend.preset;
    drawWithMouse(lx, ly, true);  int p3 = g.pend.preset;
    drawWithMouse(lx, ly, true);  int p4 = g.pend.preset;
    drawWithMouse(lx, ly, true);  int p5 = g.pend.preset;
    drawWithMouse(200.0f, 20.0f, true); int p6 = g.pend.preset;   // a click away from the arrows
    fprintf(stderr, "verify-preset-arrows: left arrow at (%.1f,%.1f), right arrow at (%.1f,%.1f) | preset %d -> right %d -> right %d -> left %d -> left %d -> left %d -> click elsewhere %d (%s) | step %d, %d, %d, %d, %d, %d\n",
            lx, ly, rx, ry, p0, p1, p2, p3, p4, p5, p6, PRESET_NAMES[g.pend.preset], p1 - p0, p2 - p1, p3 - p2, p4 - p3, p5 - p4, p6 - p5);
    return 0;
  }
  if(dumpRingPath){
    bool ok = g.audio.dumpRing(dumpRingPath);
    fprintf(stderr, "dump-ring: %s -> %s\n", ok ? "wrote" : "FAILED", dumpRingPath);
    return 0;
  }
  if(verifyTimer){
    g.startRun(true);
    // the fuse ticks in updatePlayer, which is the per-frame world update during play
    int before = g.audio.ringCount();
    Can c; c.kind = 2; c.fuse = 0.50f; c.landed = true; c.t = 0.0f; c.y = 0.07f;
    c.x = g.pos.x + 1.5f; c.z = g.pos.z;
    g.cans.push_back(c);
    float t = 0.0f, rangAt = -1.0f;
    for(int i = 0; i < 250; i++){
      g.updatePlayer(0.02f); t += 0.02f;
      if(rangAt < 0.0f && g.audio.ringCount() > before) rangAt = t;
    }
    int afterFirst = g.audio.ringCount();
    fprintf(stderr, "verify-timer: egg timer on the floor with a 0.50 s fuse rang at %.2f s of play, ring cue fired %d time(s) | %d s later fired again %d time(s) | cans in the world %d\n",
            rangAt, afterFirst - before, (int)(t - rangAt), g.audio.ringCount() - afterFirst, (int)g.cans.size());
    return 0;
  }
  if(dumpCues){
    bool ok = g.audio.dumpCues(dumpCues);
    fprintf(stderr, "dump-cues: %s -> %s\n", ok ? "wrote" : "FAILED", dumpCues);
    return 0;
  }
  if(uiTimeOverride >= 0.0f){ g.uiTime = uiTimeOverride; g.uiTimeFreeze = true; }
  if(transA >= 0){
    // freeze a screen slide mid-flight for the capture
    g.state = (transP < 0.42f) ? transA : transB;
    g.transFrom = transA; g.transTo = transB;
    g.transUp = (transB == 9 || transB == 3 || transB == 6 || transB == 8);
    g.transT = transP; g.transFreeze = true;
  }
  if(presetShot >= 0){
    g.st.applyPreset(presetShot); g.pend.applyPreset(presetShot);
    fprintf(stderr, "preset: %s render scale %d%% view distance %d m brightness %d%% fov %d deg fx0=%d fx1=%d keys zoom=%d device=%d throw=%d\n",
            PRESET_NAMES[g.st.preset], (int)(g.st.scale * 100.0f + 0.5f), (int)(g.st.fogFar + 0.5f),
            (int)(g.st.brightness * 100.0f + 0.5f), (int)(g.st.fov + 0.5f),
            g.st.fxOn[0], g.st.fxOn[1], g.st.keys[A_ZOOM], g.st.keys[A_DEVICE], g.st.keys[A_THROW]);
  }
  if(settingsShot){ g.state = 6; g.setTab = settingsTab; g.setRow = settingsRow; g.settingsReturn = 0; }
#ifdef MAZE_GLES2
  if(layoutCustom){
    // a hand-made layout, for the capture: bigger buttons, stick moved, cluster shifted
    mobileui::Layout& L = mobileui::live();
    auto at = [&](int a, float x, float y, float r){ int s2 = mobileui::slotOfAction(a); if(s2 > 0){ L.x[s2] = x; L.y[s2] = y; L.r[s2] = r; } };
    at(mobileui::A_USE,   0.860f, 0.700f, 0.115f);
    at(mobileui::A_JUMP,  0.690f, 0.700f, 0.075f);
    at(mobileui::A_THROW, 0.700f, 0.880f, 0.080f);
    at(mobileui::A_INV,   0.600f, 0.780f, 0.060f);
    at(mobileui::A_MAP,   0.900f, 0.500f, 0.050f);
    at(mobileui::A_LIGHT, 0.965f, 0.555f, 0.058f);
    at(mobileui::A_ZOOM,  0.965f, 0.415f, 0.048f);
    mobileui::sanitise(L);
    g.fixPauseOverlap();
    fprintf(stderr, "layout-custom: stick %.3f,%.3f r %.3f, use %.3f,%.3f r %.3f\n",
            L.x[0], L.y[0], L.r[0], L.x[mobileui::slotOfAction(mobileui::A_USE)], L.y[mobileui::slotOfAction(mobileui::A_USE)], L.r[mobileui::slotOfAction(mobileui::A_USE)]);
  }
  if(edLayoutShot){ g.openLayoutEditor(); if(edSelShot >= 0) g.edSel = edSelShot; }
#endif
#ifndef MAZE_GLES2
  if(updPanelShot >= 0){
    // capture only: 0 offer, 1 downloading, 2 ready
    if(updPanelShot == 0) upd::debugFakeOffer(upd::PH_OFFER, "3.19.54", "b1", 1557316, true, "MAZEBOUND v3.19.54 Windows - build b1 - footsteps and a fix");
    else if(updPanelShot == 1) upd::debugFakeOffer(upd::PH_DOWNLOADING, "3.19.54", "b1", 36458011, false, "MAZEBOUND v3.19.54 Windows - build b1");
    else if(updPanelShot == 3){ upd::debugFakeOffer(upd::PH_OFFER, "3.19.54", "b1", 1557316, true, "MAZEBOUND v3.19.54 Windows - build b1"); g.updPanel = false; }
    else upd::debugFakeOffer(upd::PH_READY, "3.19.54", "b1", 1557316, true, "MAZEBOUND v3.19.54 Windows - build b1 - footsteps and a fix");
    if(updPanelShot != 3) g.updPanel = true;
  }
#endif
  if(battSizeOverride > 0.0f) g.st.battScale = battSizeOverride;
  if(rebindShot >= 0){ g.state = 6; g.setTab = 2; g.setRow = 0; g.settingsReturn = 0; g.rebindAction = rebindShot; }
  if(tabSlide >= 0){ g.state = 6; g.setTab = tabSlide; g.setRow = 0; g.settingsReturn = 0; g.tabSlideHold = true; }
  if(diffScreen) g.state = 3;
  if(modesShot) g.state = 9;
  if(controlsShot) g.state = 8;
  if(fxAll >= 0){ for(int i = 0; i < Settings::FX_COUNT; i++) g.st.fxOn[i] = fxAll; }
  if(fxSolo >= 0 && fxSolo < Settings::FX_COUNT){
    for(int i = 0; i < Settings::FX_COUNT; i++) g.st.fxOn[i] = (i == fxSolo) ? 1 : 0;
    if(g.st.fxAmt[fxSolo] < 0.05f) g.st.fxAmt[fxSolo] = 0.6f;
  }
  if(pauseSelOverride >= 0) g.pauseSel = pauseSelOverride;
  if(endSelOverride >= 0) g.endSel = endSelOverride;
  if(peekShotOn){ g.peekForce = 1; g.peekLeanForce = peekShotLean; }
  if(standSet){ g.peekForce = 1; g.standPinned = true; g.standX = standX; g.standZ = standZ; g.standYaw = standYaw; }
  if(autorun){ if(haveSeed) g.startRun(true); else g.startRun(); }
  if(giveItem >= 0 && giveItem < IT_COUNT){ g.inv[0] = giveItem; g.inv[1] = IT_BATTERY; g.inv[2] = IT_TIMER; g.inv[3] = IT_FLASH; }
  if(atRoomShot >= 0 && atRoomShot < (int)g.maze.rooms.size()){
    const Maze::Room& rm = g.maze.rooms[atRoomShot];
    g.pos = Vec3(((float)rm.x + (float)rm.w * 0.5f) * CELL, 1.62f, ((float)rm.z + (float)rm.h * 0.5f) * CELL);
    g.yaw = 0.0f; g.pitch = -0.03f; g.bobX = g.bobY = g.bobRoll = 0.0f; g.hidden = false;
    g.updateVisibility();
  }
  if(autorun){
    if(!shot.empty()){ g.loadT = 0.0f; g.torchOn = true; }   // captures show the game lit, never the loading splash
    if(torchOffShot) g.torchOn = false;                     // --torch-off: the beam is out
    int cx = (int)(g.pos.x / CELL), cz = (int)(g.pos.z / CELL);
    int best = -1; float bestYaw = 0;
    for(int d = 0; d < 16; d++){
      float a = d * 3.14159265f / 8.0f;
      int len = 0;
      for(; len < 14; len++){
        int x = cx + (int)std::lround(-std::sin(a) * len), z = cz + (int)std::lround(-std::cos(a) * len);
        if(g.maze.isWall(x, z)) break;
      }
      if(len > best){ best = len; bestYaw = a; }
    }
    g.yaw = bestYaw;
    if(nearKey && !g.keys.empty()){
      const Key& k = g.keys[0];
      int kx = (int)(k.x / CELL), kz = (int)(k.z / CELL);
      float bestD = 1e9f;
      for(int r = 1; r <= 6; r++)
        for(int dz = -r; dz <= r; dz++)
          for(int dx = -r; dx <= r; dx++){
            int x = kx + dx, z = kz + dz;
            if(g.maze.isWall(x, z)) continue;
            if(!losClear(g.maze, x, z, kx, kz)) continue;
            float d = (float)(dx * dx + dz * dz);
            if(d < 2.0f) continue;                 // stand a few cells back so the key is in view
            float score = std::fabs(d - 1.0f);
            if(score < bestD){ bestD = score; g.pos = Vec3((x + 0.5f) * CELL, 1.62f, (z + 0.5f) * CELL); }
          }
      g.yaw = std::atan2(-(k.x - g.pos.x), -(k.z - g.pos.z));
      g.pitch = -0.42f;
    }
    if(atVent && !g.vents.empty()){
      const Vent& v = g.vents[0];
      int vx = (int)(v.x / CELL), vz = (int)(v.z / CELL);
      // stand 1.05 m from the vent centre, on the open side of the dead end, looking at it
      for(int d = 0; d < 4; d++){
        int dx = (d == 0) - (d == 1), dz = (d == 2) - (d == 3);
        if(!g.maze.isWall(vx + dx, vz + dz)){
          g.pos = Vec3(v.x + dx * 1.05f, 1.62f, v.z + dz * 1.05f);
          g.yaw = std::atan2(-(v.x - g.pos.x), -(v.z - g.pos.z));
          g.pitch = -0.55f;
          break;
        }
      }
    }
    if(atItemShot >= 0 && atItemShot < (int)g.roomItems.size()){
      // stand two metres off a room item on an open side and look straight at it
      auto& it = g.roomItems[atItemShot];
      if(atItemKind >= 0){        // a capture can put a chosen item in the piece, so every item can be shot
        it.kind = atItemKind; it.open = true; it.openT = 1.0f; it.taken = false;
      }
      int ix = (int)(it.x / CELL), iz = (int)(it.z / CELL);
      g.torchOn = true;                      // the item has to be lit to be judged
      for(float dd2 = 1.7f; dd2 >= 1.0f; dd2 -= 0.3f)
      for(int d = 0; d < 8; d++){
        float b = d * 3.14159265f / 4.0f;
        float nx = it.x + std::sin(b) * dd2, nz = it.z + std::cos(b) * dd2;
        int cx2 = (int)(nx / CELL), cz2 = (int)(nz / CELL);
        if(g.maze.isWall(cx2, cz2)) continue;
        if(!losClear(g.maze, cx2, cz2, ix, iz)) continue;
        // a capture camera: stand where the piece can be seen, then bring the piece itself to
        // 1.1 m in front of the lens so the item is framed whatever piece the seed picked
        g.pos = Vec3(nx, 1.00f, nz);
        g.eyeY = 1.00f;
        float fyaw = std::atan2(-(it.x - nx), -(it.z - nz));
        float ffx = -std::sin(fyaw), ffz = -std::cos(fyaw);
        it.x = g.pos.x + ffx * 1.55f;
        it.z = g.pos.z + ffz * 1.55f;
        g.yaw = fyaw;
        g.pitch = -0.34f;                 // knee height, looking down at the piece: the item sits on the floor
        g.updateVisibility();
        fprintf(stderr, "at-item %d type %d kind %d open %d at %.2f,%.2f cam %.2f,%.2f\n", atItemShot, it.type, it.kind, (int)it.open, it.x, it.z, nx, nz);
        break;
      }
    }
    if(nearMon && !g.monsters.empty()){
      const Monster& mn = g.monsters[0];
      int mx = (int)(mn.x / CELL), mz = (int)(mn.z / CELL);
      float bestScore = 1e9f;
      for(int r = 1; r <= 8; r++)
        for(int dz = -r; dz <= r; dz++)
          for(int dx = -r; dx <= r; dx++){
            int x = mx + dx, z = mz + dz;
            if(g.maze.isWall(x, z)) continue;
            if(!losClear(g.maze, x, z, mx, mz)) continue;
            float d = (float)(dx * dx + dz * dz);
            if(d < 4.0f) continue;
            float score = std::fabs(d - 5.0f);
            if(score < bestScore){ bestScore = score; g.pos = Vec3((x + 0.5f) * CELL, 1.62f, (z + 0.5f) * CELL); }
          }
      g.yaw = std::atan2(-(mn.x - g.pos.x), -(mn.z - g.pos.z));
      g.pitch = -0.05f;
    }

    if(dangerShot && !g.monsters.empty()){
      // a hunter in its hunting state, a few metres off with a clear line, so the danger flag
      // on the device can be seen working instead of guessed at
      Monster& mn = g.monsters[0];
      // stand the hunter in front of the player, down the corridor he is already facing, so the
      // camera, the torch cone and the creature are all on the same line
      float fx = -std::sin(g.yaw), fz = -std::cos(g.yaw);
      float placed = -1.0f;
      for(float d = 5.0f; d >= 1.6f; d -= 0.4f){
        float nx = g.pos.x + fx * d, nz = g.pos.z + fz * d;
        if(!g.maze.isWall((int)(nx / CELL), (int)(nz / CELL))){ mn.x = nx; mn.z = nz; placed = d; break; }
      }
      g_aimAtMonster = true;
      mn.state = 1;
      mn.lastSeenX = g.pos.x; mn.lastSeenZ = g.pos.z;
      mn.path.clear(); mn.pathI = 0;
      g.yaw = std::atan2(-(mn.x - g.pos.x), -(mn.z - g.pos.z));
      fprintf(stderr, "danger-shot: hunter state=%d placed=%.1f dist=%.1f\n", mn.state, placed,
              std::sqrt((mn.x - g.pos.x) * (mn.x - g.pos.x) + (mn.z - g.pos.z) * (mn.z - g.pos.z)));
    }
    if(flashShot && !g.monsters.empty()){
      // the hunter in front, then the real ultra flash, held at a chosen age so the capture shows
      // the burst itself rather than whatever frame the timer happened to be on
      Monster& mn = g.monsters[0];
      float fx = -std::sin(g.yaw), fz = -std::cos(g.yaw);
      float placed = -1.0f;
      for(float d = 5.0f; d >= 1.6f; d -= 0.4f){
        float nx = g.pos.x + fx * d, nz = g.pos.z + fz * d;
        if(!g.maze.isWall((int)(nx / CELL), (int)(nz / CELL))){ mn.x = nx; mn.z = nz; placed = d; break; }
      }
      g.yaw = std::atan2(-(mn.x - g.pos.x), -(mn.z - g.pos.z));
      mn.state = 1; mn.lastSeenX = g.pos.x; mn.lastSeenZ = g.pos.z;
      g.useUltraFlash();
      g_flashHold = flashAt;
      fprintf(stderr, "flash-shot: hunter at %.1f m, blindT %.2f, flash age held at %.2f s\n", placed, mn.blindT, flashAt);
    }
    if(lookDown) g.pitch = -0.55f;
    if(peekShotOn){
      // stand a hand's width from a wall on the right, face down the corridor, and lean
      int bx = -1, bz = -1;
      for(int z = 2; z + 2 < g.maze.H && bx < 0; z++)
        for(int x = 2; x + 2 < g.maze.W; x++)
          if(!g.maze.isWall(x, z) && g.maze.isWall(x + 1, z) && !g.maze.isWall(x, z - 1) && !g.maze.isWall(x, z - 2)){
            bx = x; bz = z; break;
          }
      if(bx < 0){ bx = (int)(g.pos.x / CELL); bz = (int)(g.pos.z / CELL); }
      g.pos = Vec3(((float)bx + 1.0f) * CELL - 0.40f, 1.62f, ((float)bz + 0.5f) * CELL);
      g.eyeY = 1.62f; g.yaw = 0.0f; g.pitch = -0.02f;
      g.lean = peekShotLean; g.bobX = g.bobY = g.bobRoll = 0.0f;
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      if(peekShotLean > 0.5f) p->in.down[g.st.keys[A_PEEK_R]] = true;
      if(peekShotLean < -0.5f) p->in.down[g.st.keys[A_PEEK_L]] = true;
      fprintf(stderr, "peek-shot: cell (%d,%d) lean %.1f eye %.2f,%.2f\n", bx, bz, g.lean, g.pos.x, g.pos.z);
    }
    if(atNoteShot && !g.notes.empty()){
      const Note& n = g.notes[0];
      int nx = (int)(n.x / CELL), nz = (int)(n.z / CELL);
      float ox = g.pos.x, oz = g.pos.z;
      if(standOffCell(g.maze, nx, nz, 1, ox, oz)) g.pos = Vec3(ox, 1.62f, oz);
      g.yaw = std::atan2(-(n.x - g.pos.x), -(n.z - g.pos.z));
      g.pitch = -0.62f;
      {
        int cidx = g.maze.idx((int)(g.notes[0].x / CELL), (int)(g.notes[0].z / CELL));
        fprintf(stderr, "at-note: notes=%d pos=%.1f,%.1f cell=%d vis=%d mesh=%d\n", (int)g.notes.size(),
                g.notes[0].x, g.notes[0].z, cidx, cidx >= 0 && cidx < (int)g.visible.size() ? g.visible[cidx] : -1, (int)g.mNote.ok);
      }
    }
    if(atDoorShot || doorOpenShot || insertShot >= 0.0f){
      g.keysTaken = g.keysNeeded;
      int dx0 = (int)(g.doorX / CELL), dz0 = (int)(g.doorZ / CELL);
      // walk the corridor out from the exit cell and stand as far back as the maze allows
      {
        int W = g.maze.W, H = g.maze.H;
        std::vector<int> dist((size_t)(W * H), -1);
        std::vector<int> q; q.push_back(dz0 * W + dx0); dist[(size_t)(dz0 * W + dx0)] = 0;
        for(size_t qi = 0; qi < q.size(); qi++){
          int c = q[qi], cx = c % W, cz = c / W;
          if(dist[(size_t)c] >= 5) continue;
          static const int nbx[4] = { 1, -1, 0, 0 }, nbz[4] = { 0, 0, 1, -1 };
          for(int k = 0; k < 4; k++){
            int nx2 = cx + nbx[k], nz2 = cz + nbz[k];
            if(nx2 < 0 || nz2 < 0 || nx2 >= W || nz2 >= H) continue;
            if(g.maze.isWall(nx2, nz2)) continue;
            int ni = nz2 * W + nx2;
            if(dist[(size_t)ni] >= 0) continue;
            dist[(size_t)ni] = dist[(size_t)c] + 1;
            q.push_back(ni);
          }
        }
        float bestD = -1.0f;
        for(size_t c = 0; c < dist.size(); c++){
          int d = dist[c];
          if(d < 2) continue;
          int cx = (int)(c % (size_t)W), cz = (int)(c / (size_t)W);
          if(!losClear(g.maze, cx, cz, dx0, dz0)) continue;
          float dd = -std::fabs((float)d - 2.0f);   // two cells back: close enough to read the detail
          if(dd > bestD){ bestD = dd; g.pos = Vec3((cx + 0.5f) * CELL, 1.62f, (cz + 0.5f) * CELL); }
        }
        if(bestD < 0.0f) g.pos = Vec3(g.doorX + std::sin(g.doorYaw) * 2.0f, 1.62f, g.doorZ + std::cos(g.doorYaw) * 2.0f);
        // square in front of the doorway, three metres back, the way you walk up to it
        {
          Mat4 R2 = matRy(g.doorYaw);
          float fx = g.doorX + R2.m[8] * 3.0f, fz = g.doorZ + R2.m[10] * 3.0f;
          if(!g.maze.isWall((int)(fx / CELL), (int)(fz / CELL))) g.pos = Vec3(fx, 1.62f, fz);
        }
        fprintf(stderr, "at-door: corridorDist=%.0f\n", bestD);
      }
      g.yaw = std::atan2(-(g.doorX - g.pos.x), -(g.doorZ - g.pos.z));
      g.pitch = -0.04f;
      if(doorOpenShot){ g.doorOpen = true; g.doorAnim = 1.0f; }
      if(insertShot >= 0.0f){
        g.keysTaken = 3; g.invKeys = 1; g.doorOpen = false; g.doorAnim = 0.0f;
        g.inserting = true; g.insT = insertShot; g.insFreeze = true;
      }
    }
    if(behindKeyShot){
      g.loadT = 0.0f;
      int picked = -1;
      for(int ki = 0; ki < (int)g.keys.size() && picked < 0; ki++){
        const Key& k = g.keys[ki];
        int kx = (int)(k.x / CELL), kz = (int)(k.z / CELL);
        for(int r = 1; r <= 5 && picked < 0; r++)
          for(int dz = -r; dz <= r && picked < 0; dz++)
            for(int dx = -r; dx <= r && picked < 0; dx++){
              int x = kx + dx, z = kz + dz;
              if(g.maze.isWall(x, z)) continue;
              g.pos = Vec3((x + 0.5f) * CELL, 1.62f, (z + 0.5f) * CELL);
              g.eyeY = 1.62f;
              if(g.seesPoint(k.x, k.z, 8.0f)) continue;      // we want a wall in the way
              g.yaw = std::atan2(-(k.x - g.pos.x), -(k.z - g.pos.z));
              g.pitch = 0.0f;
              picked = ki;
            }
      }
      fprintf(stderr, "behind-key: key=%d pos=%.1f,%.1f wallBetween=1\n", picked, g.pos.x, g.pos.z);
    }
    if(noteShot && !g.notes.empty()){ g.noteIdx = 0; g.noteOpen = true; }
  if(mapShot){ g.mapOpen = true; if(devAnimHold < 0.0f) g.devAnim = 1.0f; }
    if(invShot){ g.keysTaken = 2; g.invKeys = 2; g.invBatteries = 1; g.toast("KEY TAKEN"); }
    if(inVent || encounterShot){
      if(!g.vents.empty()){
        const Vent& v = g.vents[0];
        int vx = (int)(v.x / CELL), vz = (int)(v.z / CELL);
        for(int dd = 0; dd < 4; dd++){
          int dx = (dd == 0) - (dd == 1), dz = (dd == 2) - (dd == 3);
          if(!g.maze.isWall(vx + dx, vz + dz)){ g.yaw = std::atan2(-(float)dx, -(float)dz); break; }
        }
        g.hideX = v.x; g.hideZ = v.z;
        g.pos = Vec3(v.x, 1.18f, v.z);
        g.eyeY = 1.18f;
        g.hidden = true;
      }
    }
    if(faceItemShot >= 0 && faceItemShot < (int)g.roomItems.size()){
      // stand in front of a piece of furniture with the crosshair on it, so the prompt is up
      const auto& it = g.roomItems[faceItemShot];
      g.pos = Vec3(it.x + it.fx * 1.7f, 1.62f, it.z + it.fz * 1.7f);
      g.eyeY = 1.62f; g.crouching = false; g.hidden = false;
      g.yaw = std::atan2(-(it.x - g.pos.x), -(it.z - g.pos.z));
      g.pitch = -0.16f;
      for(int k = 0; k < 512; k++){ p->in.down[k] = false; p->in.pressed[k] = false; }
      g.updatePlayer(0.016f);
      fprintf(stderr, "face-item %d: type=%d lookItem=%d lookBed=%d dist=%.2f\n", faceItemShot, it.type, g.lookItem, g.lookBed,
              std::sqrt((it.x - g.pos.x) * (it.x - g.pos.x) + (it.z - g.pos.z) * (it.z - g.pos.z)));
    }
    if(toastShot){
      // three of the same and three different: one line with X3, the rest wait their turn
      g.toast("CHARGE TOPPED UP"); g.toast("CHARGE TOPPED UP"); g.toast("CHARGE TOPPED UP");
      g.toast("BOTTLE THROWN"); g.toast("KEY TAKEN"); g.toast("THE LAMP IS FULL");
      for(int k = 0; k < 512; k++){ p->in.down[k] = false; p->in.pressed[k] = false; }
    }
    if(underBedShot){
      for(auto& it : g.roomItems){
        if(it.type != 4) continue;
        g.hideX = it.x; g.hideZ = it.z;
        g.pos = Vec3(it.x, 0.30f, it.z);
        g.eyeY = 0.30f; g.hidden = true; g.crouching = true;
        g.yaw = std::atan2(-it.fx, -it.fz);       // look out from under it, the way it faces
        g.pitch = 0.03f;
        break;
      }
    }
    if(encounterShot){
      g.startEncounter();
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      for(int i2 = 0; i2 < 62; i2++){ g.updateEncounter(0.05f); }
    }
    if(batteryShot && !g.batteries.empty()){
      const Battery& b = g.batteries[0];
      int bx = (int)(b.x / CELL), bz = (int)(b.z / CELL);
      for(int dd = 0; dd < 4; dd++){
        int dx = (dd == 0) - (dd == 1), dz = (dd == 2) - (dd == 3);
        if(!g.maze.isWall(bx + dx, bz + dz)){
          g.pos = Vec3(b.x + dx * 1.15f, 1.62f, b.z + dz * 1.15f);
          g.yaw = std::atan2(-(b.x - g.pos.x), -(b.z - g.pos.z));
          g.pitch = -0.62f;
          break;
        }
      }
    }
    if(canShot){
      // drop a can on the floor a couple of metres ahead so the shot shows one
      float cp = std::cos(g.pitch);
      Can c;
      c.x = g.pos.x - std::sin(g.yaw) * cp * 1.55f;
      c.z = g.pos.z - std::cos(g.yaw) * cp * 2.4f;
      c.y = 0.07f; c.landed = true; c.t = 0.0f; c.spin = 0.6f;
      g.cans.push_back(c);
      g.pitch = -0.50f;
    }
    if(wantPause) g.state = 2;
    if(winShot){ g.state = 4; g.timeSec = 187.0f; g.keysNeeded = DIFFS[g.diffSel].keys; g.keysTaken = g.keysNeeded; g.newBest = true; }
    if(loseShot){ g.state = 5; g.timeSec = 94.0f; }
  }
  if(mazeStatsShot){
    int n = 40; double de = 0, ju = 0, cy = 0, mx = 0, av = 0, ce = 0, pl = 0;
    double rm = 0, rc = 0, mn = 0, mxs = 0; int worstDead = 0, minRooms = 999, maxRooms = 0;
    for(int i = 0; i < n; i++){
      Maze mm; generateMaze(mm, 1000u + (uint32_t)i * 7919u);
      MazeStats st = mazeStats(mm);
      de += st.deadEnds; ju += st.junctions; cy += st.cycles; mx += st.maxRun; av += st.avgRun; ce += st.cells; pl += st.plazas;
      rm += st.rooms; rc += st.roomCells; mn += st.minSide; mxs += st.maxSide;
      if(st.deadEnds > worstDead) worstDead = st.deadEnds;
      if(st.rooms < minRooms) minRooms = st.rooms;
      if(st.rooms > maxRooms) maxRooms = st.rooms;
    }
    fprintf(stderr, "maze-stats: seeds=%d cells=%.0f deadEnds=%.1f(worst %d) junctions=%.1f plazas=%.1f cycles=%.1f maxStraight=%.1f avgStraight=%.2f\n",
            n, ce / n, de / n, worstDead, ju / n, pl / n, cy / n, mx / n, av / n);
    fprintf(stderr, "maze-rooms: rooms=%.1f (min %d max %d) roomCells=%.0f avgSide=%.1fx%.1f\n",
            rm / n, minRooms, maxRooms, rc / n, mn / n, mxs / n);
    return 0;
  }
  if(verifyPreview){
    g.buildPreview();
    uint32_t a1 = gridHash(g.maze);
    int keys1 = (int)g.maze.keyCells.size(), mon1 = (int)g.maze.monsterCells.size();
    g.startRun(true);
    uint32_t a2 = gridHash(g.maze);
    fprintf(stderr, "verify-preview: preview=%08x run=%08x match=%s keys=%d/%d monsters=%d/%d state=%d\n",
            a1, a2, a1 == a2 ? "YES" : "NO", keys1, (int)g.maze.keyCells.size(),
            mon1, (int)g.maze.monsterCells.size(), g.state);
    return 0;
  }
  if(verifyStage3){
    g.diffSel = 2;                      // NORMAL
    g.startRun(false);
    // find an open direction to walk in
    int cx = (int)(g.pos.x / CELL), cz = (int)(g.pos.z / CELL);
    float bestYaw = 0; int bestLen = -1;
    for(int d = 0; d < 16; d++){
      float ang = d * 3.14159265f / 8.0f; int len = 0;
      for(; len < 10; len++){
        int x = cx + (int)std::lround(-std::sin(ang) * len), z = cz + (int)std::lround(-std::cos(ang) * len);
        if(g.maze.isWall(x, z)) break;
      }
      if(len > bestLen){ bestLen = len; bestYaw = ang; }
    }
    Vec3 start = g.pos;
    float startEye = g.eyeY;
    auto measure = [&](bool crouch, bool run) -> float {
      g.pos = start; g.eyeY = startEye; g.yaw = bestYaw; g.grounded = true; g.vy = 0; g.stamina = 1.0f;
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      p->in.down[g.st.keys[A_FWD]] = true;
      p->in.down[g.st.keys[A_CROUCH]] = crouch;
      p->in.down[g.st.keys[A_RUN]] = run;
      float x0 = g.pos.x, z0 = g.pos.z;
      g.updatePlayer(0.1f);
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      return std::sqrt((g.pos.x - x0) * (g.pos.x - x0) + (g.pos.z - z0) * (g.pos.z - z0));
    };
    float walkD = measure(false, false), crouchD = measure(true, false), runD = measure(false, true);
    // crouch eye height after a moment
    g.pos = start; g.eyeY = startEye; g.yaw = bestYaw;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    p->in.down[g.st.keys[A_CROUCH]] = true;
    for(int i2 = 0; i2 < 30; i2++) g.updatePlayer(0.05f);
    float crouchEye = g.eyeY;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    for(int i2 = 0; i2 < 30; i2++) g.updatePlayer(0.05f);
    float standEye = g.eyeY;
    // jump: leaves the ground and lands again
    g.pos = start; g.eyeY = startEye; g.grounded = true; g.vy = 0;
    p->in.pressed[g.st.keys[A_JUMP]] = true;
    g.updatePlayer(0.02f);
    p->in.pressed[g.st.keys[A_JUMP]] = false;
    float jumpPeak = 0;
    for(int i2 = 0; i2 < 60; i2++){ g.updatePlayer(0.02f); jumpPeak = std::max(jumpPeak, g.eyeY); }
    bool landed = g.grounded;
    // noise: a hunter with no line of sight should go investigate a noise near it
    int heard = -1, before = -1;
    if(!g.monsters.empty()){
      Monster& mn = g.monsters[0];
      before = mn.state;
      // put the player far away so this cannot be vision
      g.pos = Vec3((g.maze.exitX + 0.5f) * CELL, 1.62f, (g.maze.exitZ + 0.5f) * CELL);
      g.emitNoise(mn.x + 2.0f, mn.z, NOISE_DROP);
      heard = mn.state;
    }
    // HELL patrol speed
    float hellPatrol = DIFFS[5].patrol;
    fprintf(stderr, "verify-stage3: walk=%.2f crouch=%.2f run=%.2f m/s | eye crouch=%.2f stand=%.2f | jumpPeak=%.2f landed=%d | hunter state before=%d afterNoise=%d | hellPatrol=%.1f | cans=%d\n",
            walkD * 10.0f, crouchD * 10.0f, runD * 10.0f, crouchEye, standEye, jumpPeak, landed ? 1 : 0, before, heard, hellPatrol, (int)g.cans.size());
    return 0;
  }
  if(verifyStage4){
    int rows[6] = {0};
    for(int di = 0; di < 6; di++){
      g.diffSel = di;
      g.startRun(false);
      rows[di] = (int)g.vents.size() * 1000 + (int)g.batteries.size();
    }
    // encounter: hold your breath while it listens
    g.diffSel = 2;
    g.startRun(false);
    {                                     // the vents are gone: the bed is the hiding place now
      for(auto& it : g.roomItems) if(it.type == 4){
        g.hidden = true; g.hideX = it.x; g.hideZ = it.z;
        g.pos.x = g.hideX; g.pos.z = g.hideZ;
        g.startEncounter();
        break;
      }
    }
    int steps = (int)((g.enc.total + 2.0f) / 0.05f);
    float survT = 0;
    for(int i2 = 0; i2 < steps && g.enc.active; i2++){
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      p->in.down[g.st.keys[A_JUMP]] = g.enc.listening;
      g.updateEncounter(0.05f);
      survT = g.enc.t;
    }
    int afterGood = g.state;
    // encounter: never hold your breath
    g.diffSel = 2; g.startRun(false);
    {
      for(auto& it : g.roomItems) if(it.type == 4){
        g.hidden = true; g.hideX = it.x; g.hideZ = it.z;
        g.pos.x = g.hideX; g.pos.z = g.hideZ;
        g.startEncounter();
        break;
      }
    }
    int caughtAt = -1;
    for(int i2 = 0; i2 < steps && g.enc.active; i2++){
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      g.updateEncounter(0.05f);
      if(g.state == 5){ caughtAt = (int)g.enc.t; break; }
    }
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    fprintf(stderr, "verify-stage4: vents/loose batteries per difficulty:");
    for(int di = 0; di < 6; di++)
      fprintf(stderr, " %s=%d/%d", DIFFS[di].label, rows[di] / 1000, rows[di] % 1000);
    fprintf(stderr, " (vents removed, every difficulty must read 0) | encounter %s | heldBreath survived=%.0fs state=%d (1=still playing) | neverHeld caughtAfter=%ds state=%d\n",
            "from under a bed", survT, afterGood, caughtAt, g.state);
    return 0;
  }
  for(int k = 0; k < 512; k++) p->in.mousePressed[k % 3] = false;
  if(verifyPack){
    g.startRun(true);
    const int KINDS[4] = { IT_BATTERY, IT_BOTTLE, IT_FLASH, IT_ENERGY };
    auto packN = [&](int n){ for(int i = 0; i < 4; i++) g.inv[i] = (i < n) ? KINDS[i] : -1; };
    auto packStr = [&](){ char b[64]; snprintf(b, sizeof b, "%d %d %d %d", g.inv[0], g.inv[1], g.inv[2], g.inv[3]); return std::string(b); };
    int pieces = 0, empties = 0, withItem = 0, beds = 0;
    for(int i = 0; i < (int)g.roomItems.size(); i++){
      if(g.roomItems[i].type == 4){ beds++; continue; }
      pieces++;
      if(g.roomItems[i].kind < 0) empties++; else withItem++;
    }
    fprintf(stderr, "verify-pack: %d pieces in this maze (%d beds skipped), %d empty, %d with an item\n",
            pieces, beds, empties, withItem);

    // A. an empty piece and room in the pack: this is the common search, 8 pieces in every 10
    packN(0);
    int aTried = 0, aOpened = 0, aAdded = 0, aClaimedItem = 0;
    for(int i = 0; i < (int)g.roomItems.size(); i++){
      if(g.roomItems[i].type == 4 || g.roomItems[i].kind >= 0 || g.roomItems[i].taken) continue;
      aTried++;
      if(g.takeRoomItem(i)){ aOpened++; if(g.inv[0] >= 0 || g.inv[1] >= 0 || g.inv[2] >= 0 || g.inv[3] >= 0) aClaimedItem++; }
    }
    for(int i = 0; i < 4; i++) if(g.inv[i] >= 0) aAdded++;
    fprintf(stderr, "verify-pack A empty piece, empty pack: %d searched, %d opened, %d of those put something in the pack, pack after %s\n",
            aTried, aOpened, aClaimedItem, packStr().c_str());

    // B. a nearly full pack: three slots taken, one free, every piece in the maze, twice
    int bTried = 0, bTaken = 0, bRefused = 0, bOpenedWhileRefused = 0, bLost = 0, bItems = 0;
    for(int pass = 0; pass < 2; pass++){
      for(int i = 0; i < (int)g.roomItems.size(); i++){ g.roomItems[i].taken = false; g.roomItems[i].open = false; }
      packN(3);
      for(int i = 0; i < (int)g.roomItems.size(); i++){
        if(g.roomItems[i].type == 4) continue;
        bTried++;
        bool hadItem = g.roomItems[i].kind >= 0;
        bool ok = g.takeRoomItem(i);
        if(ok){ bTaken++; if(hadItem) bItems++; }
        else {
          bRefused++;
          if(g.roomItems[i].open) bOpenedWhileRefused++;
          if(hadItem && g.roomItems[i].taken) bLost++;      // refused and the item went anyway
        }
      }
    }
    fprintf(stderr, "verify-pack B three of four slots full, one free: %d searches, %d accepted (%d of them items, the rest empty pieces), %d refused, %d opened while refusing, %d items lost\n",
            bTried, bTaken, bItems, bRefused, bOpenedWhileRefused, bLost);

    // C. the suspect: all four slots full, every piece in the maze, three passes over the lot
    int cTried = 0, cTaken = 0, cRefused = 0, cOpenedWhileRefused = 0, cLost = 0, cItems = 0;
    for(int pass = 0; pass < 3; pass++){
      for(int i = 0; i < (int)g.roomItems.size(); i++){ g.roomItems[i].taken = false; g.roomItems[i].open = false; }
      packN(4);
      for(int i = 0; i < (int)g.roomItems.size(); i++){
        if(g.roomItems[i].type == 4) continue;
        cTried++;
        bool hadItem = g.roomItems[i].kind >= 0;
        bool ok = g.takeRoomItem(i);
        if(ok){ cTaken++; if(hadItem) cItems++; }
        else {
          cRefused++;
          if(g.roomItems[i].open) cOpenedWhileRefused++;
          if(hadItem && g.roomItems[i].taken) cLost++;
        }
      }
    }
    fprintf(stderr, "verify-pack C full pack: %d searches over 3 passes, %d accepted (%d of them items, the rest empty pieces), %d refused, %d opened while refusing, %d items lost, pack holds %s\n",
            cTried, cTaken, cItems, cRefused, cOpenedWhileRefused, cLost, packStr().c_str());

    // D. the real search flow, through updatePlayer, with a full pack and with three of four
    auto realSearch = [&](int fill){
      int idx = -1;
      for(int i = 0; i < (int)g.roomItems.size(); i++)
        if(g.roomItems[i].kind >= 0 && !g.roomItems[i].taken){ idx = i; break; }
      if(idx < 0) return std::string("no piece with an item");
      g.roomItems[idx].open = false; g.roomItems[idx].taken = false;
      packN(fill);
      g.searchIdx = idx; g.searchT = 1.19f; g.searchX = g.pos.x; g.searchZ = g.pos.z;
      g.updatePlayer(0.02f);
      g.updatePlayer(0.02f);
      char b[160];
      snprintf(b, sizeof b, "%d of 4 full: returned, piece shut=%d item inside=%d pack %s",
               fill, g.roomItems[idx].open ? 0 : 1, g.roomItems[idx].taken ? 0 : 1, packStr().c_str());
      return std::string(b);
    };
    fprintf(stderr, "verify-pack D real search: %s | %s | %s\n",
            realSearch(4).c_str(), realSearch(3).c_str(), realSearch(0).c_str());
    fprintf(stderr, "verify-pack: finished without a crash\n");
    return 0;
  }
  if(verifyZoom){
    g.startRun(true);
    const float step = 1.0f / 60.0f;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    float t = 0.0f;
    p->in.down[g.st.keys[A_ZOOM]] = true;
    while(g.zoomT < 1.0f && t < 8.0f){ g.updatePlayer(step); t += step; }
    float tin = t, fovIn = g.effFov;
    p->in.down[g.st.keys[A_ZOOM]] = false;
    t = 0.0f;
    while(g.zoomT > 0.0f && t < 8.0f){ g.updatePlayer(step); t += step; }
    char kbz[32];
    fprintf(stderr, "verify-zoom: in %.2f s to %.2fx (fov %.1f from %.1f), out %.2f s | key %s\n",
            tin, 1.0f + 1.35f * 1.0f, fovIn, g.st.fov, t, Settings::keyName(g.st.keys[A_ZOOM], kbz, sizeof kbz));
    return 0;
  }
  if(verifyUse){
    g.startRun(true);
    g.diffSel = (diffOverride >= 0) ? diffOverride : 2;
    g.inv[0] = IT_BATTERY; g.inv[1] = IT_ENERGY; g.invSel = 0;
    g.battery = 0.40f;
    for(int k = 0; k < 512; k++){ p->in.down[k] = false; p->in.pressed[k] = false; }
    for(int k = 0; k < 3; k++) p->in.mousePressed[k] = false;
    p->in.mousePressed[1] = true;              // right click
    g.updatePlayer(0.02f);
    p->in.mousePressed[1] = false;
    float afterBatt = g.battery;
    int slot0 = g.inv[0];
    g.invSel = 1; g.boostT = 0.0f; g.canCooldown = 0.0f;
    p->in.mousePressed[1] = true;
    g.updatePlayer(0.02f);
    p->in.mousePressed[1] = false;
    fprintf(stderr, "verify-use: right click on a battery slot: charge 40%% -> %d%%, slot now %d | right click on the energy can: boost %.0f s, slot now %d\n",
            (int)(afterBatt * 100.0f + 0.5f), slot0, g.boostT, g.inv[1]);
    return 0;
  }
  if(verifyBed){
    g.startRun(true);
    g.diffSel = (diffOverride >= 0) ? diffOverride : 2;
    int bed = -1;
    for(int i = 0; i < (int)g.roomItems.size(); i++) if(g.roomItems[i].type == 4){ bed = i; break; }
    if(bed < 0){ fprintf(stderr, "verify-bed: no bed in this maze\n"); return 0; }
    const float bx = g.roomItems[bed].x, bz = g.roomItems[bed].z;
    const float fx = g.roomItems[bed].fx, fz = g.roomItems[bed].fz;
    auto standInFront = [&](){
      g.pos = Vec3(bx + fx * 2.0f, 1.62f, bz + fz * 2.0f);
      g.eyeY = 1.62f; g.hidden = false; g.crouching = false;
      g.yaw = std::atan2(-(bx - g.pos.x), -(bz - g.pos.z));
      g.pitch = -0.30f;
      for(int k = 0; k < 512; k++){ p->in.down[k] = false; p->in.pressed[k] = false; }
      p->in.mousePressed[0] = p->in.mousePressed[1] = false;
    };
    standInFront();
    for(int i2 = 0; i2 < 10; i2++) g.updatePlayer(0.02f);
    p->in.mousePressed[0] = true;
    g.updatePlayer(0.02f);
    p->in.mousePressed[0] = false;
    int standingHid = g.hidden;
    standInFront();
    p->in.down[g.st.keys[A_CROUCH]] = true;
    for(int i2 = 0; i2 < 20; i2++) g.updatePlayer(0.02f);
    float crouchEye = g.eyeY;
    p->in.mousePressed[0] = true;
    g.updatePlayer(0.02f);
    p->in.mousePressed[0] = false;
    int crouchHid = g.hidden;
    for(int i2 = 0; i2 < 40; i2++){ p->in.down[g.st.keys[A_CROUCH]] = true; g.updatePlayer(0.02f); }
    float underEye = g.eyeY;
    float offX = g.pos.x - bx, offZ = g.pos.z - bz;
    int chaseKept = 0; float gaveUpAfter = -1.0f;
    if(!g.monsters.empty()){
      Monster& mn = g.monsters[0];
      mn.x = bx + fx * 6.0f; mn.z = bz + fz * 6.0f;
      mn.state = 1; mn.unseenT = 0.0f; mn.lastSeenX = g.pos.x; mn.lastSeenZ = g.pos.z;
      float t = 0.0f;
      for(int i2 = 0; i2 < 400 && mn.state == 1; i2++){
        g.updateGame(0.05f); t += 0.05f;
        if(mn.state == 1) chaseKept++;
        if(g.state != 1) break;
      }
      if(mn.state != 1) gaveUpAfter = (int)(t * 10.0f) / 10;
      if(g.state != 1) gaveUpAfter = -2.0f;
    }
    g.enc.active = false;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    p->in.mousePressed[0] = true;
    g.updatePlayer(0.02f);
    p->in.mousePressed[0] = false;
    int outAgain = g.hidden ? 0 : 1;
    fprintf(stderr, "verify-bed: bed at (%.1f,%.1f) facing (%.0f,%.0f) | one left click while standing hides him=%d | crouching first, click hides him=%d (eye %.2f) | under eye=%.2f offset from the bed %.2f m | chasing hunter kept the chase %d ticks then state=%d (gave up after %.1fs) | out again on a second click=%d\n",
            bx, bz, fx, fz, standingHid, crouchHid, crouchEye, underEye,
            std::sqrt(offX * offX + offZ * offZ), chaseKept, g.monsters.empty() ? -1 : g.monsters[0].state, gaveUpAfter, outAgain);
    return 0;
  }
  if(verifyFurniture){
    g.startRun(true);                     // keep the maze, fill the rooms
    int big = 0, pieces = 0, items = 0, beds = 0, under10 = 0, wrongItems = 0;
    int minPieces = 999, maxPieces = 0;
    int inWall = 0, onDoorway = 0, notAgainstWall = 0;
    for(int r = 0; r < (int)g.maze.rooms.size() && r < 64; r++){
      const Maze::Room& rm = g.maze.rooms[r];
      if(rm.w < 4 || rm.h < 4 || rm.w * rm.h < 20) continue;
      int pc = 0, ic = 0, bc = 0, wallc = 0, doorc = 0, nowallc = 0;
      for(auto& it : g.roomItems){
        int cx = (int)(it.x / CELL), cz = (int)(it.z / CELL);
        if(cx < rm.x || cx >= rm.x + rm.w || cz < rm.z || cz >= rm.z + rm.h) continue;
        pc++;
        if(it.kind >= 0) ic++;
        if(it.type == 4) bc++;
        if(g.maze.isWall(cx, cz)) wallc++;
        bool dw = false;
        if(cx == rm.x && !g.maze.isWall(cx - 1, cz)) dw = true;
        if(cx == rm.x + rm.w - 1 && !g.maze.isWall(cx + 1, cz)) dw = true;
        if(cz == rm.z && !g.maze.isWall(cx, cz - 1)) dw = true;
        if(cz == rm.z + rm.h - 1 && !g.maze.isWall(cx, cz + 1)) dw = true;
        if(dw) doorc++;
        int wl = g.maze.isWall(cx - 1, cz) ? 1 : 0, wr = g.maze.isWall(cx + 1, cz) ? 1 : 0;
        int wu = g.maze.isWall(cx, cz - 1) ? 1 : 0, wd = g.maze.isWall(cx, cz + 1) ? 1 : 0;
        if(wl + wr + wu + wd == 0) nowallc++;
      }
      big++; pieces += pc; items += ic; beds += bc;
      inWall += wallc; onDoorway += doorc; notAgainstWall += nowallc;
      minPieces = std::min(minPieces, pc); maxPieces = std::max(maxPieces, pc);
      if(pc < 10) under10++;
      if(ic != 2) wrongItems++;
      if(getenv("MAZE_ROOM_DUMP") && r == atoi(getenv("MAZE_ROOM_DUMP"))){
        for(int cz = rm.z - 1; cz <= rm.z + rm.h; cz++){
          char line[256]; int n = 0;
          for(int cx = rm.x - 1; cx <= rm.x + rm.w && n < 250; cx++){
            char ch = g.maze.isWall(cx, cz) ? '#' : '.';
            for(auto& it : g.roomItems){
              if((int)(it.x / CELL) == cx && (int)(it.z / CELL) == cz) ch = (it.type == 4) ? 'B' : 'F';
            }
            line[n++] = ch;
          }
          line[n] = 0;
          fprintf(stderr, "verify-furniture: |%s|\n", line);
        }
      }
      int elig = 0, doorways = 0;
      for(int cx = rm.x; cx < rm.x + rm.w; cx++)
        for(int cz = rm.z; cz < rm.z + rm.h; cz++){
          if(g.maze.isWall(cx, cz)) continue;
          int wl = g.maze.isWall(cx - 1, cz) ? 1 : 0, wr = g.maze.isWall(cx + 1, cz) ? 1 : 0;
          int wu = g.maze.isWall(cx, cz - 1) ? 1 : 0, wd = g.maze.isWall(cx, cz + 1) ? 1 : 0;
          bool dw = false;
          if(cx == rm.x && !g.maze.isWall(cx - 1, cz)) dw = true;
          if(cx == rm.x + rm.w - 1 && !g.maze.isWall(cx + 1, cz)) dw = true;
          if(cz == rm.z && !g.maze.isWall(cx, cz - 1)) dw = true;
          if(cz == rm.z + rm.h - 1 && !g.maze.isWall(cx, cz + 1)) dw = true;
          if(dw){ doorways++; continue; }
          if(wl + wr + wu + wd == 0) continue;
          if(wl + wr + wu + wd >= 3) continue;
          elig++;
        }
      if(pc < 10 || ic != 2)
        fprintf(stderr, "verify-furniture: room %d is %dx%d cells, %d eligible cells (%d doorways), %d pieces, %d items, %d beds\n",
                r, rm.w, rm.h, elig, doorways, pc, ic, bc);
    }
    fprintf(stderr, "verify-furniture: rooms=%d big rooms=%d | pieces=%d (min %d max %d, rooms under 10: %d) items=%d beds=%d (rooms not exactly 2 items: %d) | in a wall=%d on a doorway=%d with no wall beside it=%d | loose batteries on the floor=%d\n",
            (int)g.maze.rooms.size(), big, pieces, minPieces, maxPieces, under10, items, beds, wrongItems,
            inWall, onDoorway, notAgainstWall, (int)g.batteries.size());
    return 0;
  }
  if(verifyHunter){
    g.diffSel = (diffOverride >= 0) ? diffOverride : 2;
    g.startRun(false);
    // park the player far from the hunters so nothing ends the run, then let the world tick
    g.pos.x = (g.maze.exitX + 0.5f) * CELL; g.pos.z = (g.maze.exitZ + 0.5f) * CELL;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    fprintf(stderr, "verify-hunter: hunters=%d\n", (int)g.monsters.size());
    for(size_t mi = 0; mi < g.monsters.size(); mi++){
      Monster& mn = g.monsters[mi];
      float x0 = mn.x, z0 = mn.z;
      int st0 = mn.state;
      int steps = 0, moving = 0;
      for(int i2 = 0; i2 < 300; i2++){
        float bx = mn.x, bz = mn.z;
        g.updateGame(0.05f);
        steps++;
        if(std::fabs(mn.x - bx) + std::fabs(mn.z - bz) > 1e-4f) moving++;
      }
      float travelled = std::sqrt((mn.x - x0) * (mn.x - x0) + (mn.z - z0) * (mn.z - z0));
      fprintf(stderr, "  hunter %d: state %d->%d moved %.2f m over %.1f s (%.2f m/s), frames moving %d/%d, pathLen=%d pathI=%d pauseT=%.2f repathT=%.2f\n",
              (int)mi, st0, mn.state, travelled, steps * 0.05f, travelled / (steps * 0.05f), moving, steps,
              (int)mn.path.size(), mn.pathI, mn.pauseT, mn.repathT);
    }
    // chase: drop a hunter down an open corridor from the player and see whether it closes
    g.startRun(false);
    if(!g.monsters.empty()){
      Monster& mn = g.monsters[0];
      int pcx = (int)std::floor(g.pos.x / CELL), pcz = (int)std::floor(g.pos.z / CELL);
      int bx = -1, bz = -1, bestD = 99;
      for(int dx = -4; dx <= 4; dx++) for(int dz = -4; dz <= 4; dz++){
        if(!dx && !dz) continue;
        int cx = pcx + dx, cz = pcz + dz;
        if(g.solidAt((cx + 0.5f) * CELL, (cz + 0.5f) * CELL)) continue;
        int sx = (dx > 0) - (dx < 0), sz = (dz > 0) - (dz < 0);
        int ax = pcx, az = pcz; bool ok = true;
        while(ax != cx || az != cz){ ax += sx; az += sz; if(g.solidAt((ax + 0.5f) * CELL, (az + 0.5f) * CELL)){ ok = false; break; } }
        if(!ok) continue;
        int d = std::abs(dx) + std::abs(dz);
        if(d < bestD){ bestD = d; bx = cx; bz = cz; }
      }
      if(bx >= 0){
        mn.x = (bx + 0.5f) * CELL; mn.z = (bz + 0.5f) * CELL;
        mn.state = 1; mn.lastSeenX = g.pos.x; mn.lastSeenZ = g.pos.z;
        mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1; mn.unseenT = 0; mn.repathT = 0;
        float d0 = std::sqrt((g.pos.x - mn.x) * (g.pos.x - mn.x) + (g.pos.z - mn.z) * (g.pos.z - mn.z));
        float closest = d0;
        for(int i2 = 0; i2 < 60; i2++){
          g.updateGame(0.05f);
          float d = std::sqrt((g.pos.x - mn.x) * (g.pos.x - mn.x) + (g.pos.z - mn.z) * (g.pos.z - mn.z));
          if(d < closest) closest = d;
          if(g.state == 5) break;
        }
        fprintf(stderr, "  chase: gap %.2f m -> closest %.2f m in 3.0 s (hunterState %d, caught=%d)\n",
                d0, closest, mn.state, g.state == 5 ? 1 : 0);
      } else fprintf(stderr, "  chase: no open corridor found\n");
    }
    return 0;
  }
  if(verifyFlash){
    g.diffSel = 2;
    g.startRun(false);
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    if(g.monsters.empty()){ fprintf(stderr, "verify-flash: no hunters on this difficulty\n"); return 0; }
    Monster& mn = g.monsters[0];
    float fx = -std::sin(g.yaw), fz = -std::cos(g.yaw);
    float placed = -1.0f;
    for(float d = 8.0f; d >= 1.6f; d -= 0.4f){
      float nx = g.pos.x + fx * d, nz = g.pos.z + fz * d;
      if(!g.maze.isWall((int)(nx / CELL), (int)(nz / CELL))){ mn.x = nx; mn.z = nz; placed = d; break; }
    }
    if(placed < 0.0f){   // no straight corridor: take any open cell within a few metres
      int pcx0 = (int)(g.pos.x / CELL), pcz0 = (int)(g.pos.z / CELL);
      for(int r = 1; r <= 6 && placed < 0.0f; r++)
        for(int dx2 = -r; dx2 <= r && placed < 0.0f; dx2++)
          for(int dz2 = -r; dz2 <= r; dz2++){
            if(std::abs(dx2) != r && std::abs(dz2) != r) continue;
            int cx = pcx0 + dx2, cz = pcz0 + dz2;
            if(g.maze.isWall(cx, cz)) continue;
            float wx = (cx + 0.5f) * CELL, wz = (cz + 0.5f) * CELL;
            float wd = std::sqrt((wx - g.pos.x) * (wx - g.pos.x) + (wz - g.pos.z) * (wz - g.pos.z));
            if(wd < 4.0f) continue;                    // far enough that the freeze is visible as a gap
            mn.x = wx; mn.z = wz; placed = wd; break;
          }
    }
    for(int i2 = 0; i2 < 20; i2++) g.updateGame(0.05f);      // one second of chase first
    int stBefore = mn.state;
    float x0 = mn.x, z0 = mn.z;
    g.useUltraFlash();
    // sample the burst envelope at real ages, so the numbers on the report are the ones the light uses
    float keep = g.flashT, env[5] = {0,0,0,0,0};
    const float ages[5] = {0.02f, 0.10f, 0.30f, 0.70f, 1.20f};
    float envPeak = 0.0f;
    for(int k = 0; k < 5; k++){ g.flashT = g.flashDur - ages[k]; env[k] = g.ultraFlashEnv(); if(env[k] > envPeak) envPeak = env[k]; }
    g.flashT = keep;
    fprintf(stderr, "verify-flash: hunter %.1f m away, state %d -> %d, blindT %.2f s, burst peak %.2f, at 0.10 s %.2f, at 0.30 s %.2f, at 0.70 s %.2f, at 1.20 s %.2f\n",
            placed, stBefore, mn.state, mn.blindT, envPeak, env[1], env[2], env[3], env[4]);
    float maxDrift = 0.0f, releaseT = -1.0f, lastX = mn.x, lastZ = mn.z;
    bool caught = false;
    for(int i2 = 0; i2 < 140; i2++){                          // 7 s at 50 ms
      float t = (i2 + 1) * 0.05f;
      g.updateGame(0.05f);
      float d = std::sqrt((mn.x - x0) * (mn.x - x0) + (mn.z - z0) * (mn.z - z0));
      if(t < 5.0f && d > maxDrift) maxDrift = d;
      if(releaseT < 0.0f && mn.blindT <= 0.0f) releaseT = t;
      lastX = mn.x; lastZ = mn.z;
      if(g.state == 5) caught = true;
    }
    fprintf(stderr, "verify-flash: drift while blinded %.3f m, blind released at %.2f s, caught in 7 s: %d, state now %d, moved after release %.2f m\n",
            maxDrift, releaseT, caught ? 1 : 0, mn.state,
            std::sqrt((mn.x - x0) * (mn.x - x0) + (mn.z - z0) * (mn.z - z0)));
    return 0;
  }
  if(verifyMap){
    g.diffSel = 2;
    g.startRun(false);
    g.mapOpen = true;
    Vec3 before = g.pos;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    p->in.down[g.st.keys[A_FWD]] = true;
    for(int i2 = 0; i2 < 24; i2++){ g.updatePlayer(0.05f); g.updateGame(0.05f); }
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    float moved = std::sqrt((g.pos.x - before.x) * (g.pos.x - before.x) + (g.pos.z - before.z) * (g.pos.z - before.z));
    fprintf(stderr, "verify-map: state=%d mapStillOpen=%d movedWithMapOpen=%.2f m\n", g.state, g.mapOpen ? 1 : 0, moved);
    return 0;
  }
  if(verifyInteract){
    g.diffSel = 2;
    g.startRun(false);
    int near = 0, aimed = 0, aimedOff = 0, boundMouse = 0, keyAlsoInteracts = 0;
    if(!g.notes.empty()){
      const Note& n = g.notes[0];
      g.pos.x = n.x + 1.0f; g.pos.z = n.z;
      g.yaw = std::atan2(-(n.x - g.pos.x), -(n.z - g.pos.z));
      g.updatePlayer(0.01f);
      near = (g.nearNote >= 0) ? 1 : 0;
      aimed = g.aimedAt(n.x, n.z, 0.966f) ? 1 : 0;
      g.yaw += 0.70f;                       // look about 40 degrees off the note
      aimedOff = g.aimedAt(n.x, n.z, 0.966f) ? 1 : 0;
    }
    boundMouse = (g.st.keys[A_INTERACT] < 0) ? 1 : 0;
    for(int a = 0; a < A_COUNT; a++) if(a != A_INTERACT && g.st.keys[a] == g.st.keys[A_INTERACT]) keyAlsoInteracts = 1;
    fprintf(stderr, "verify-interact: nearNote=%d aimedOnIt=%d aimedAfterTurningAway=%d interactBoundToMouse=%d\n",
            near, aimed, aimedOff, boundMouse);
    return 0;
  }
  if(verifyStage5){
    g.diffSel = 2;
    g.startRun(false);
    int notes = (int)g.notes.size(), notesMentionKeys = 0, notesMentionCode = 0;
    for(auto& nt : g.notes){
      if(nt.text.find("KEY") != std::string::npos) notesMentionKeys++;
      if(nt.text.find("CODE IS") != std::string::npos || nt.text.find("KEYPAD") != std::string::npos) notesMentionCode++;
    }
    // stand at the door, looking at it
    auto faceDoor = [&](){
      g.pos = Vec3(g.doorX + std::sin(g.doorYaw) * 1.7f, 1.62f, g.doorZ + std::cos(g.doorYaw) * 1.7f);
      g.eyeY = 1.62f; g.pitch = 0.0f; g.hidden = false; g.enc.active = false;
      g.yaw = std::atan2(-(g.doorX - g.pos.x), -(g.doorZ - g.pos.z));
      g.updatePlayer(0.01f);
    };
    // the key goes in on the interact button now, which is the left mouse button by default
    auto interactClick = [&](){
      int ib2 = g.st.keys[A_INTERACT] < 0 ? (-g.st.keys[A_INTERACT] - 1) : -1;
      if(ib2 >= 0 && ib2 < 3) p->in.mousePressed[ib2] = true;
      else if(ib2 < 0) p->in.pressed[g.st.keys[A_INTERACT]] = true;
      g.updatePlayer(0.016f); g.updateGame(0.016f);
      p->in.mousePressed[0] = p->in.mousePressed[1] = p->in.mousePressed[2] = false;
      for(int k = 0; k < 512; k++) p->in.pressed[k] = false;
    };
    // a) one key short, nothing carried: the door stays shut
    faceDoor();
    g.doorOpen = false; g.doorAnim = 0.0f;
    g.keysTaken = g.keysNeeded - 1; g.invKeys = 0;
    int nearDoorA = g.nearDoor ? 1 : 0, aimedA = g.aimedAt(g.doorX, g.doorZ, 0.966f) ? 1 : 0;
    interactClick();
    int shutBelowCount = g.doorOpen ? 0 : 1;
    // b) one key short, carrying the last key: it flies in, then the door opens
    faceDoor();
    g.doorOpen = false; g.doorAnim = 0.0f;
    g.keysTaken = g.keysNeeded - 1; g.invKeys = 1;
    interactClick();
    int flying = g.inserting ? 1 : 0;
    float t0 = g.insT;
    g.updateGame(0.20f);
    int doorShutMidFlight = g.doorOpen ? 0 : 1;
    int keysBeforeLanding = g.keysTaken;
    float t1 = g.insT;
    for(int i = 0; i < 40; i++) g.updateGame(0.02f);   // let the flight finish
    int openOnLastKey = g.doorOpen ? 1 : 0;
    int keysInserted = g.keysTaken, keysLeftInHand = g.invKeys;
    // c) with every key already turned, a click on the door opens it
    faceDoor();
    g.doorOpen = false; g.doorAnim = 0.0f;
    g.keysTaken = g.keysNeeded; g.invKeys = 0;
    // interact is on the left mouse button by default, so drive it there
    int ib = g.st.keys[A_INTERACT] < 0 ? (-g.st.keys[A_INTERACT] - 1) : -1;
    if(ib >= 0 && ib < 3) p->in.mousePressed[ib] = true;
    else if(ib < 0) p->in.pressed[g.st.keys[A_INTERACT]] = true;
    g.updatePlayer(0.016f); g.updateGame(0.016f);
    p->in.mousePressed[0] = p->in.mousePressed[1] = p->in.mousePressed[2] = false;
    for(int k = 0; k < 512; k++) p->in.pressed[k] = false;
    int openOnClick = g.doorOpen ? 1 : 0;
    fprintf(stderr, "verify-stage5: notes=%d notesMentionKeys=%d notesMentionCode=%d keysNeeded=%d nearDoor=%d aimedAtDoor=%d doorShutBelowCount=%d keyFlightStarted=%d flightT0=%.2f flightT1=%.2f doorShutMidFlight=%d keysBeforeLanding=%d openOnLastKey=%d keysInserted=%d keysLeftInHand=%d openOnClick=%d\n",
            notes, notesMentionKeys, notesMentionCode, g.keysNeeded, nearDoorA, aimedA, shutBelowCount, flying, t0, t1, doorShutMidFlight, keysBeforeLanding, openOnLastKey, keysInserted, keysLeftInHand, openOnClick);
    return 0;
  }
  if(verifyAudio){
    // The placement of a hunter's sound: bearing around the player, distance, wall in between.
    // These are the same numbers the live loop feeds the mixer.
    fprintf(stderr, "verify-audio: bearing dist pan gain cutoff wall  (yaw 0 = facing -Z, + = right)\n");
    const float angs[8] = { 0.0f, 45.0f, 90.0f, 135.0f, 180.0f, 225.0f, 270.0f, 315.0f };
    const float dds[3] = { 4.0f, 12.0f, 24.0f };
    for(int oi = 0; oi < 2; oi++)
      for(int di = 0; di < 3; di++)
        for(int ai = 0; ai < 8; ai++){
          float a = angs[ai] * 3.14159265f / 180.0f;
          float dx = std::sin(a), dz = -std::cos(a);          // player at the origin, yaw 0
          float pan = clampf(dx, -1.0f, 1.0f);                 // right vector is (1,0)
          float gain = g.audio.hunterStepGain(dds[di], (float)oi);
          float cut = g.audio.hunterStepCutoff(dds[di], (float)oi);
          fprintf(stderr, "  %6.0f deg %5.1f m  pan %+5.2f  gain %.3f  cutoff %.2f  wall %d\n",
                  angs[ai], dds[di], pan, gain, cut, oi);
        }
    // the same cues rendered offline through the same synth and pan law, into one stereo wav
    bool wrote = g.audio.dumpHunter(audioOut.c_str());
    fprintf(stderr, "verify-audio: stereo render %s -> %s\n", wrote ? "written" : "FAILED", audioOut.c_str());
    return 0;
  }
  if(verifyLight){
    // What a surface is worth under the old lighting and the new. Same arithmetic as the
    // fragment shader: base colour 0.5, brightness 1.0.
    auto lum = [](float base, float amb, float spot, float pool){
      float col = base * (amb + spot * 0.93f + pool);
      col = col * 1.18f;
      return col / (col + 0.62f);
    };
    auto poolAt = [](float d){ return 0.34f / (1.0f + 2.30f * d * d) * 0.65f; };
    auto spotAt = [](float d){ float a = 1.0f / (1.0f + 0.07f * d * d); float sp = a * 4.4f; return sp / (1.0f + sp * 0.45f); };
    fprintf(stderr, "verify-light A: down the beam, torch on\n  dist   old    new\n");
    float oldReach = 0, newReach = 0;
    for(int i = 1; i <= 24; i++){
      float d = (float)i;
      float o = lum(0.5f, 0.42f * 0.55f, spotAt(d), 0.0f);
      float n = lum(0.5f, 0.42f * 0.035f, spotAt(d), poolAt(d));
      if(i <= 6 || i % 3 == 0) fprintf(stderr, "  %3.0f m  %.3f  %.3f\n", d, o, n);
      if(o > 0.055f) oldReach = d;
      if(n > 0.055f) newReach = d;
    }
    fprintf(stderr, "verify-light B: a wall beside you, outside the beam\n  dist   old(torch on)  new(torch on)  new(torch off)\n");
    float oldSide = 0, newSideOn = 0, newSideOff = 0;
    for(int i = 1; i <= 10; i++){
      float d = (float)i;
      float o = lum(0.5f, 0.42f * 0.55f, 0.0f, 0.0f);
      float nOn = lum(0.5f, 0.42f * 0.035f, 0.0f, poolAt(d));
      float nOff = nOn;
      fprintf(stderr, "  %3.0f m   %.3f          %.3f          %.3f\n", d, o, nOn, nOff);
      if(o > 0.055f) oldSide = d;
      if(nOn > 0.055f) newSideOn = d;
      if(nOff > 0.055f) newSideOff = d;
    }
    fprintf(stderr, "  beam-lit readable to: old %.0f m, new %.0f m\n", oldReach, newReach);
    fprintf(stderr, "  off-beam readable to: old %.0f m, new %.0f m (torch off %.0f m)\n", oldSide, newSideOn, newSideOff);
    fprintf(stderr, "  ambient multiplier: %.3f -> %.3f (%.1f%% of what it was)\n",
            0.42f * 0.55f, 0.42f * 0.035f, (0.42f * 0.035f) / (0.42f * 0.55f) * 100.0f);
    return 0;
  }
  if(verifySearch){
    // Break line of sight on a chasing hunter and time what it does next: how long it keeps
    // going to where it last saw you, where it listens, and how long before it finds you again.
    // Scenario 1 stands still 6-13 m away with no line of sight; scenario 2 vanishes 30 m off.
    for(int scenario = 0; scenario < 2; scenario++){
      g.diffSel = (diffOverride >= 0) ? diffOverride : 2;
      g.buildWorld(4242);
      g.startRun(true);
      g.loadT = 0.0f;
      g.pos = Vec3((g.maze.spawnX + 0.5f) * CELL, 1.62f, (g.maze.spawnZ + 0.5f) * CELL);
      g.eyeY = 1.62f; g.hidden = false; g.enc.active = false;
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      if(g.monsters.empty()){ fprintf(stderr, "verify-search: no hunters at this difficulty\n"); return 0; }
      Monster& mn = g.monsters[0];
      int pcx = (int)(g.pos.x / CELL), pcz = (int)(g.pos.z / CELL);
      int bx = -1, bz = -1, bestD = 999;
      for(int dx = -6; dx <= 6; dx++) for(int dz = -6; dz <= 6; dz++){
        if(!dx && !dz) continue;
        int cx = pcx + dx, cz = pcz + dz;
        if(g.solidAt((cx + 0.5f) * CELL, (cz + 0.5f) * CELL)) continue;
        if(!losClear(g.maze, cx, cz, pcx, pcz)) continue;
        int d = std::abs(std::abs(dx) + std::abs(dz) - 5);      // about five cells off
        if(d < bestD){ bestD = d; bx = cx; bz = cz; }
      }
      if(bx < 0){ fprintf(stderr, "verify-search: no open cell with a line to the spawn\n"); return 0; }
      mn.x = (bx + 0.5f) * CELL; mn.z = (bz + 0.5f) * CELL;
      mn.state = 1; mn.unseenT = 0.0f; mn.lastSeenX = g.pos.x; mn.lastSeenZ = g.pos.z;
      mn.path.clear(); mn.pathI = 0; mn.goalX = mn.goalZ = -1; mn.repathT = 0.0f;
      for(int i = 0; i < 10; i++) g.updateGame(0.05f);        // half a second of real chase
      fprintf(stderr, "verify-search [%s]: diff=%s hunter %.1f m away, chasing=%d\n",
              scenario == 0 ? "stand still, no line of sight" : "vanish 30 m away",
              DIFFS[g.diffSel].label,
              std::sqrt((mn.x - g.pos.x) * (mn.x - g.pos.x) + (mn.z - g.pos.z) * (mn.z - g.pos.z)),
              mn.state == 1);
      int tx = -1, tz = -1;
      float bestScore = 1e9f;
      for(int dx = -34; dx <= 34; dx++) for(int dz = -34; dz <= 34; dz++){
        int cx = pcx + dx, cz = pcz + dz;
        if(cx < 0 || cz < 0 || cx >= g.maze.W || cz >= g.maze.H) continue;
        if(g.solidAt((cx + 0.5f) * CELL, (cz + 0.5f) * CELL)) continue;
        if(losClear(g.maze, cx, cz, (int)(mn.x / CELL), (int)(mn.z / CELL))) continue;
        float px2 = (cx + 0.5f) * CELL, pz2 = (cz + 0.5f) * CELL;
        float d = std::sqrt((px2 - mn.x) * (px2 - mn.x) + (pz2 - mn.z) * (pz2 - mn.z));
        if(scenario == 0){
          if(d < 6.0f || d > 13.0f) continue;
          float score = std::fabs(d - 9.0f);
          if(score < bestScore){ bestScore = score; tx = cx; tz = cz; }
        } else {
          if(d < 26.0f || d > 36.0f) continue;
          float score = std::fabs(d - 30.0f);
          if(score < bestScore){ bestScore = score; tx = cx; tz = cz; }
        }
      }
      if(tx < 0){ fprintf(stderr, "  no cell to stand in\n"); continue; }
      g.pos = Vec3((tx + 0.5f) * CELL, 1.62f, (tz + 0.5f) * CELL);
      g.eyeY = 1.62f;
      for(size_t oi = 1; oi < g.monsters.size(); oi++){
        Monster& other = g.monsters[oi];
        int ox = -1, oz = -1; float obest = 1e9f;
        for(int dx = -30; dx <= 30; dx += 3) for(int dz = -30; dz <= 30; dz += 3){
          int cx = tx + dx, cz = tz + dz;
          if(cx < 1 || cz < 1 || cx >= g.maze.W - 1 || cz >= g.maze.H - 1) continue;
          if(g.solidAt((cx + 0.5f) * CELL, (cz + 0.5f) * CELL)) continue;
          float d = std::sqrt((float)(dx * dx + dz * dz));
          if(d < 22.0f) continue;
          float sc = std::fabs(d - 24.0f);
          if(sc < obest){ obest = sc; ox = cx; oz = cz; }
        }
        if(ox >= 0){ other.x = (ox + 0.5f) * CELL; other.z = (oz + 0.5f) * CELL;
                     other.state = 0; other.path.clear(); other.pathI = 0;
                     other.goalX = other.goalZ = -1; other.pauseT = 999.0f; other.listenT = 0.0f; }
      }
      fprintf(stderr, "  moved to cell %d,%d: %.1f m from the hunter, line of sight %d, game state %d\n",
              tx, tz, std::sqrt((mn.x - g.pos.x) * (mn.x - g.pos.x) + (mn.z - g.pos.z) * (mn.z - g.pos.z)),
              losClear(g.maze, tx, tz, (int)(mn.x / CELL), (int)(mn.z / CELL)) ? 1 : 0, g.state);
      float escAng = std::atan2(g.pos.x - mn.x, g.pos.z - mn.z);
      int prevState = mn.state, prevPts = mn.searchPts;
      float tSearch = -1.0f, tEnd = -1.0f, tCaught = -1.0f, tReacq = -1.0f;
      float listenTotal = 0.0f, tListen = -1.0f;
      for(int i = 0; i < 2400; i++){                           // 120 s
        g.updateGame(0.05f);
        float t = (i + 1) * 0.05f;
        if(tSearch < 0.0f && mn.state == 2) tSearch = t;
        if(mn.listenT > 0.0f && tListen < 0.0f) tListen = t;
        if(mn.listenT <= 0.0f && tListen >= 0.0f){ listenTotal += t - tListen; tListen = -1.0f; }
        if(mn.searchPts != prevPts){
          float ddx2 = mn.x - mn.lastSeenX, ddz2 = mn.z - mn.lastSeenZ;
          float bang = std::atan2(mn.x - mn.lastSeenX, mn.z - mn.lastSeenZ) - mn.searchAng;
          while(bang > 3.14159265f) bang -= 6.2831853f;
          while(bang < -3.14159265f) bang += 6.2831853f;
          float dfrom = std::sqrt(ddx2 * ddx2 + ddz2 * ddz2);
          fprintf(stderr, "  search point %d at %.1f s: hunter %.1f m from where it lost you, %+.0f deg off your trail, listened %.1f s\n",
                  mn.searchPts, t, dfrom, bang * 180.0f / 3.14159265f, listenTotal);
          prevPts = mn.searchPts;
        }
        if(mn.state == 1 && prevState == 2){ tReacq = t; break; }
        if(g.state == 5){ tCaught = t; break; }
        if(prevState == 2 && mn.state == 0){ tEnd = t; break; }
        prevState = mn.state;
      }
      if(tSearch >= 0) fprintf(stderr, "  lost sight -> started searching at %.1f s\n", tSearch);
      else fprintf(stderr, "  never started searching\n");
      if(tReacq >= 0){
        float apAng = std::atan2(mn.x - g.pos.x, mn.z - g.pos.z);
        float diff = apAng - escAng;
        while(diff > 3.14159265f) diff -= 6.2831853f;
        while(diff < -3.14159265f) diff += 6.2831853f;
        fprintf(stderr, "  saw you again at %.1f s, %.1f m away, from %.0f deg off the line you left by\n",
                tReacq, std::sqrt((mn.x - g.pos.x) * (mn.x - g.pos.x) + (mn.z - g.pos.z) * (mn.z - g.pos.z)),
                diff * 180.0f / 3.14159265f);
      } else if(tCaught >= 0){
        fprintf(stderr, "  caught you at %.1f s (walked into you while searching)\n", tCaught);
      } else if(tEnd >= 0){
        fprintf(stderr, "  gave up at %.1f s after %d search points, back to patrol\n", tEnd, mn.searchPts);
      } else fprintf(stderr, "  still searching at 120 s (state %d, %d points)\n", mn.state, mn.searchPts);
    }
    return 0;
  }
  if(verifyHunters){
    fprintf(stderr, "verify-hunters: diff hunters caughtAfter nearestStart nearest20s hunterMetres20s\n");
    for(int d = 1; d <= 5; d++){
      g.diffSel = d;
      g.buildWorld(700 + d);
      g.startRun(true);
      g.loadT = 0.0f;
      int n = (int)g.monsters.size();
      // stand where the player actually starts, and do not move
      float bestClear = 1e9f;
      g.pos = Vec3((g.maze.spawnX + 0.5f) * CELL, 1.62f, (g.maze.spawnZ + 0.5f) * CELL);
      for(auto& mn : g.monsters){
        float dx = mn.x - g.pos.x, dz = mn.z - g.pos.z;
        bestClear = std::min(bestClear, std::sqrt(dx * dx + dz * dz));
      }
      g.eyeY = 1.62f; g.hidden = false; g.enc.active = false;
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      for(int k = 0; k < 3; k++) p->in.mousePressed[k] = false;
      float nearest0 = bestClear, nearest20 = 0.0f, hunterMetres = 0.0f;
      float caughtAt = -1.0f;
      std::vector<float> px0, pz0;
      for(auto& mn : g.monsters){ px0.push_back(mn.x); pz0.push_back(mn.z); }
      for(int i = 0; i < 2400; i++){          // up to 120 s standing still
        g.updateGame(0.05f);
        if(i == 399){                          // 20 s in
          nearest20 = 1e9f;
          for(auto& mn : g.monsters){
            float dx = mn.x - g.pos.x, dz = mn.z - g.pos.z;
            nearest20 = std::min(nearest20, std::sqrt(dx * dx + dz * dz));
          }
          for(size_t k = 0; k < g.monsters.size(); k++)
            hunterMetres += std::sqrt((g.monsters[k].x - px0[k]) * (g.monsters[k].x - px0[k]) +
                                      (g.monsters[k].z - pz0[k]) * (g.monsters[k].z - pz0[k]));
        }
        if(g.state == 4 || g.state == 5){ caughtAt = (i + 1) * 0.05f; break; }
      }
      // the roster, the kinds as spawned, and the measured walking speed of each one
      fprintf(stderr, "  %-9s hunters=%d caughtAfter=%.1f s nearestStart=%.1f m nearest20s=%.1f m hunterMetres20s=%.1f m roster=%s\n",
              DIFFS[d].label, n, caughtAt, nearest0, nearest20, hunterMetres, DIFFS[d].roster);
      for(size_t k = 0; k < g.monsters.size(); k++){
        const Monster& mn = g.monsters[k];
        float m = std::sqrt((mn.x - px0[k]) * (mn.x - px0[k]) + (mn.z - pz0[k]) * (mn.z - pz0[k]));
        fprintf(stderr, "    hunter %d %-8s patrol %.2f m/s chase %.2f m/s sight %.1f m gave up after %.2f s no sight | walked %.2f m in 20 s\n",
                (int)k, KIND_NAME[mn.kind], DIFFS[d].patrol * mn.speedMul, DIFFS[d].chase * mn.speedMul,
                DIFFS[d].vision * mn.visionMul, DIFFS[d].loseSight * mn.loseMul, m);
      }
    }
    // the bat and the still crouch: same bat, same cell, crouched first and then standing
    {
      auto batTest = [&](bool crouched, const char* what) -> void {
        g.diffSel = 5;                           // HELL: two bats in the roster
        g.buildWorld(733); g.startRun(true); g.loadT = 0.0f;
        Monster* bat = nullptr;
        for(auto& mn : g.monsters) if(mn.kind == KIND_BAT){ bat = &mn; break; }
        if(!bat){ fprintf(stderr, "bat-crouch: no bat on HELL\n"); return; }
        for(int k = 0; k < 512; k++) p->in.down[k] = false;
        for(int k = 0; k < 3; k++) p->in.mousePressed[k] = false;
        // crouched: the key held and the flag set, because this harness steps updateGame only
        if(crouched){ p->in.down[g.st.keys[A_CROUCH]] = true; g.crouching = true; }
        int bcx = (int)(bat->x / CELL), bcz = (int)(bat->z / CELL);
        int px = -1, pz = -1;
        for(int rad = 2; rad <= 6 && px < 0; rad++)
          for(int dz = -rad; dz <= rad && px < 0; dz++)
            for(int dx = -rad; dx <= rad && px < 0; dx++){
              int cx2 = bcx + dx, cz2 = bcz + dz;
              if(cx2 < 1 || cz2 < 1 || cx2 >= g.maze.W - 1 || cz2 >= g.maze.H - 1) continue;
              if(g.maze.isWall(cx2, cz2)) continue;
              if(!losClear(g.maze, cx2, cz2, bcx, bcz)) continue;
              px = cx2; pz = cz2;
            }
        if(px < 0){ fprintf(stderr, "bat-crouch: no cell with line of sight\n"); return; }
        g.pos = Vec3((px + 0.5f) * CELL, crouched ? 1.05f : 1.62f, (pz + 0.5f) * CELL);
        g.eyeY = crouched ? 1.05f : 1.62f; g.hidden = false; g.enc.active = false;
        g.prevPX = g.pos.x; g.prevPZ = g.pos.z;   // the teleport must not read as running
        float dist = std::sqrt((bat->x - g.pos.x) * (bat->x - g.pos.x) + (bat->z - g.pos.z) * (bat->z - g.pos.z));
        bat->path.clear(); bat->pathI = 0; bat->goalX = bat->goalZ = -1; bat->pauseT = 999.0f; bat->state = 0;
        float tSaw = -1.0f;
        for(int i = 0; i < 100; i++){             // 5 s, standing or crouched on the same spot
          g.updateGame(0.05f);
          if(bat->state == 1){ tSaw = (i + 1) * 0.05f; break; }
        }
        fprintf(stderr, "bat-crouch: bat at %.1f m, %s (crouch flag %d, player speed %.2f m/s) -> saw you: %s%.2f s, sight range %.1f m\n",
                dist, what, g.crouching ? 1 : 0, g.playerSpd,
                tSaw >= 0.0f ? "YES after " : "no, held for ", tSaw >= 0.0f ? tSaw : 5.0f,
                DIFFS[5].vision * bat->visionMul);
      };
      batTest(true, "crouched and still for 5.0 s");
      batTest(false, "standing");
    }
    // the corner: see the player, then break line of sight and time how long it keeps chasing
    {
      auto cornerTest = [&](int kind) -> void {
        g.diffSel = 5;
        g.buildWorld(733); g.startRun(true); g.loadT = 0.0f;
        Monster* m = nullptr;
        for(auto& mn : g.monsters) if(mn.kind == kind){ m = &mn; break; }
        if(!m){ fprintf(stderr, "corner: no %s on HELL\n", KIND_NAME[kind]); return; }
        for(int k = 0; k < 512; k++) p->in.down[k] = false;
        for(int k = 0; k < 3; k++) p->in.mousePressed[k] = false;
        int mcx = (int)(m->x / CELL), mcz = (int)(m->z / CELL);
        int seenX = -1, seenZ = -1, hideX = -1, hideZ = -1;
        for(int dz = -7; dz <= 7; dz++) for(int dx = -7; dx <= 7; dx++){
          int cx2 = mcx + dx, cz2 = mcz + dz;
          if(cx2 < 1 || cz2 < 1 || cx2 >= g.maze.W - 1 || cz2 >= g.maze.H - 1) continue;
          if(g.maze.isWall(cx2, cz2)) continue;
          float dd = std::sqrt((float)(dx * dx + dz * dz)) * CELL;
          if(dd < 2.0f || dd > 6.0f) continue;
          bool los = losClear(g.maze, cx2, cz2, mcx, mcz);
          if(los && seenX < 0){ seenX = cx2; seenZ = cz2; }
          if(!los && hideX < 0 && seenX >= 0){ hideX = cx2; hideZ = cz2; }
        }
        if(seenX < 0 || hideX < 0){ fprintf(stderr, "corner: no open/blocked pair for %s\n", KIND_NAME[kind]); return; }
        g.pos = Vec3((seenX + 0.5f) * CELL, 1.62f, (seenZ + 0.5f) * CELL);
        g.prevPX = g.pos.x; g.prevPZ = g.pos.z; g.eyeY = 1.62f; g.hidden = false; g.enc.active = false;
        m->pauseT = 999.0f; m->path.clear(); m->pathI = 0; m->goalX = m->goalZ = -1; m->state = 0;
        float tSee = -1.0f;
        for(int i = 0; i < 60; i++){ g.updateGame(0.05f); if(m->state == 1){ tSee = (i + 1) * 0.05f; break; } }
        if(tSee < 0.0f){ fprintf(stderr, "corner: %s never saw you in the open\n", KIND_NAME[kind]); return; }
        // step round the corner: same hunter, player now out of sight
        g.pos = Vec3((hideX + 0.5f) * CELL, 1.62f, (hideZ + 0.5f) * CELL);
        g.prevPX = g.pos.x; g.prevPZ = g.pos.z;
        m->speedMul = 0.0f;      // held still, so this times the give-up alone and not a re-sighting
        float tGiveUp = -1.0f;
        for(int i = 0; i < 400; i++){                 // 20 s
          g.updateGame(0.05f);
          if(m->state != 1){ tGiveUp = (i + 1) * 0.05f; break; }
        }
        fprintf(stderr, "corner: %-8s saw you in %.2f s, then out of sight (hunter held still) it stopped chasing after %s%.2f s (state %d)\n",
                KIND_NAME[kind], tSee, tGiveUp >= 0.0f ? "" : "more than 20.00 s, ", tGiveUp >= 0.0f ? tGiveUp : 20.0f, m->state);
      };
      cornerTest(KIND_SKEL);
      cornerTest(KIND_BAT);
      cornerTest(KIND_SLIME);
    }
    return 0;
  }
  if(verifyDoor){
    g.diffSel = 2;
    g.buildWorld(4242); g.startRun(true);
    g.loadT = 0.0f;
    Mat4 R = matRy(g.doorYaw);
    Vec3 az(R.m[8], 0.0f, R.m[10]);              // the door's outward normal
    int ex = (int)(g.doorX / CELL), ez = (int)(g.doorZ / CELL);
    // stand in an open cell in front of the doorway, 2 to 4 cells back, with a clear line to it
    float sx2 = g.doorX + az.x * 2.4f, sz2 = g.doorZ + az.z * 2.4f;
    float bestScore = 1e9f;
    Vec3 ax(R.m[0], 0.0f, R.m[2]);
    for(int r = 2; r <= 5; r++)
      for(int dz = -r; dz <= r; dz++)
        for(int dx = -r; dx <= r; dx++){
          int x = ex + dx, z = ez + dz;
          if(g.maze.isWall(x, z)) continue;
          if(!losClear(g.maze, x, z, ex, ez)) continue;
          float px = (x + 0.5f) * CELL - g.doorX, pz = (z + 0.5f) * CELL - g.doorZ;
          float lx = px * ax.x + pz * ax.z, lz = px * az.x + pz * az.z;
          if(std::fabs(lx) > 1.0f) continue;              // straight in front of the opening
          if(lz < 1.6f || lz > 5.0f) continue;
          float score = std::fabs(lz - 2.6f);
          if(score < bestScore){ bestScore = score; sx2 = (x + 0.5f) * CELL; sz2 = (z + 0.5f) * CELL; }
        }
    auto standOff = [&](){
      g.pos = Vec3(sx2, 1.62f, sz2);
      g.eyeY = 1.62f; g.pitch = 0.0f; g.hidden = false; g.enc.active = false; g.vy = 0.0f;
      g.yaw = std::atan2(-(g.doorX - g.pos.x), -(g.doorZ - g.pos.z));
      g.updatePlayer(0.0001f);
    };
    auto along = [&](){ float dx = g.pos.x - g.doorX, dz = g.pos.z - g.doorZ; return dx * az.x + dz * az.z; };
    auto walkIn = [&](float secs){
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      p->in.down[g.st.keys[A_FWD]] = true;
      for(int i = 0; i < (int)(secs / 0.0125f); i++){
        g.updatePlayer(0.0125f);
        if(getenv("MAZE_DBG_WALK") && i % 40 == 0)
          fprintf(stderr, "    step %d pos %.2f,%.2f yaw %.2f hidden=%d grounded=%d dFwd=%d vy=%.2f cellOpen=%d\n",
                  i, g.pos.x, g.pos.z, g.yaw, g.hidden ? 1 : 0, g.grounded ? 1 : 0,
                  g.aDown(A_FWD) ? 1 : 0, g.vy,
                  g.maze.isWall((int)((g.pos.x - 0.4f) / CELL), (int)(g.pos.z / CELL)) ? 0 : 1);
      }
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      return along();
    };
    g.doorOpen = false; g.doorAnim = 0.0f;
    standOff();
    float startLz = along();
    float closedEnd = walkIn(3.0f);
    float closedPos[2] = { g.pos.x, g.pos.z };
    g.doorOpen = true; g.doorAnim = 1.0f;
    standOff();
    float openEnd = walkIn(3.0f);
    fprintf(stderr, "verify-door: start=%.2f m pastThreshold | shut: ended %.2f m at %.1f,%.1f | open: ended %.2f m at %.1f,%.1f\n",
            startLz, closedEnd, closedPos[0], closedPos[1], openEnd, g.pos.x, g.pos.z);
    return 0;
  }
  if(verifyKeys){
    g.diffSel = 2;
    g.buildWorld(4242); g.startRun(true);
    g.loadT = 0.0f;                                   // no loading splash: the world pass must run
    // for every key: one stand with a clear line to it, one stand with a wall in between
    int losSpots = 0, losDrawn = 0, wallSpots = 0, wallDrawn = 0, wallCulled = 0;
    for(int ki = 0; ki < (int)g.keys.size(); ki++){
      const Key& k = g.keys[(size_t)ki];
      int kx = (int)(k.x / CELL), kz = (int)(k.z / CELL);
      bool haveLos = false, haveWall = false;
      for(int r = 2; r <= 6 && !(haveLos && haveWall); r++)
        for(int dz = -r; dz <= r && !(haveLos && haveWall); dz++)
          for(int dx = -r; dx <= r && !(haveLos && haveWall); dx++){
            int x = kx + dx, z = kz + dz;
            if(g.maze.isWall(x, z)) continue;
            g.pos = Vec3((x + 0.5f) * CELL, 1.62f, (z + 0.5f) * CELL);
            g.eyeY = 1.62f;
            g.yaw = std::atan2(-(k.x - g.pos.x), -(k.z - g.pos.z));
            g.pitch = 0.0f;
            g.updatePlayer(0.0001f);                 // keep the player state settled for the render
            bool los = g.seesPoint(k.x, k.z, 30.0f);
            g.render();
            unsigned bit = (ki < 32) ? (1u << ki) : 0u;
            if(los && !haveLos){ losSpots++; losDrawn += (g.dbgKeyMask & bit) ? 1 : 0; haveLos = true; }
            if(!los && !haveWall){ wallSpots++; wallDrawn += (g.dbgKeyMask & bit) ? 1 : 0;
                                   wallCulled += (g.dbgKeyCullMask & bit) ? 1 : 0; haveWall = true; }
          }
    }
    fprintf(stderr, "verify-keys: keys=%d clearLineSpots=%d targetMarkersDrawn=%d wallInTheWaySpots=%d targetMarkersDrawnThroughWall=%d targetsHiddenByWall=%d\n",
            (int)g.keys.size(), losSpots, losDrawn, wallSpots, wallDrawn, wallCulled);
    return 0;
  }
  if(verifyPick){
    // stand next to a room item, aim at it, and take it through the same call the key press uses
    g.diffSel = 2; g.startRun(false); g.loadT = 0.0f;
    int idx = -1; float best = 1e9f;
    for(int i = 0; i < (int)g.roomItems.size(); i++){
      if(g.roomItems[i].taken) continue;
      if(g.roomItems[i].kind != IT_ENERGY) continue;
      float d = std::fabs(g.roomItems[i].x - g.pos.x) + std::fabs(g.roomItems[i].z - g.pos.z);
      if(d < best){ best = d; idx = i; }
    }
    if(idx < 0){ fprintf(stderr, "verify-pick: no room item to take\n"); return 0; }
    float ix = g.roomItems[idx].x, iz = g.roomItems[idx].z;
    g.pos = Vec3(ix, 1.62f, iz + 1.8f);
    g.yaw = std::atan2(-(ix - g.pos.x), -(iz - g.pos.z));
    g.pitch = -0.35f;
    g.updateVisibility();
    g.lookItem = idx;
    fprintf(stderr, "verify-pick: before slot0=%d slot1=%d taken=%d\n", g.inv[0], g.inv[1], (int)g.roomItems[idx].taken);
    bool ok = g.takeRoomItem(idx);
    fprintf(stderr, "verify-pick: after  ok=%d slot0=%d (want %d) slot1=%d taken=%d\n",
            (int)ok, g.inv[0], IT_ENERGY, g.inv[1], (int)g.roomItems[idx].taken);
    // and the second one goes into the next slot, not on top of the first
    int idx2 = -1; float best2 = 1e9f;
    for(int i = 0; i < (int)g.roomItems.size(); i++){
      if(g.roomItems[i].taken) continue;
      float d = std::fabs(g.roomItems[i].x - ix) + std::fabs(g.roomItems[i].z - iz);
      if(d < best2){ best2 = d; idx2 = i; }
    }
    if(idx2 >= 0){
      bool ok2 = g.takeRoomItem(idx2);
      fprintf(stderr, "verify-pick: second ok=%d slot0=%d slot1=%d (want slot0 kept %d)\n",
              (int)ok2, g.inv[0], g.inv[1], IT_ENERGY);
    }
    int left = 0; for(auto& it : g.roomItems) if(!it.taken) left++;
    fprintf(stderr, "verify-pick: items left in the maze %d\n", left);
    return 0;
  }
  if(verifyPeek){
  // peek culling: leaning must never cull a cell the player could already see, and it must
  // add the cells the leaned eye can see round the corner that the body cell could not.
  {
    int bx0 = 0, bz0 = 0, bestOpen = -1;
    for(int z = 1; z + 1 < g.maze.H; z++)
      for(int x = 1; x + 1 < g.maze.W; x++){
        if(g.maze.isWall(x, z)) continue;
        // a corner: open ahead (+x) and open left (+z), wall behind-right, so a lean right
        // looks past the wall corner into the next corridor
        int openN = (!g.maze.isWall(x+1,z)) + (!g.maze.isWall(x-1,z)) + (!g.maze.isWall(x,z+1)) + (!g.maze.isWall(x,z-1));
        if(openN >= 3 && openN > bestOpen){ bestOpen = openN; bx0 = x; bz0 = z; }
      }
    g.diffSel = 2; g.startRun(false); g.loadT = 0.0f;
    g.pos = Vec3(((float)bx0 + 0.5f) * CELL, 1.62f, ((float)bz0 + 0.5f) * CELL);
    g.yaw = 0.0f; g.pitch = 0.0f; g.hidden = false;
    int n = g.maze.W * g.maze.H;
    auto flood = [&](int ox, int oz, std::vector<unsigned char>& out){
      out.assign((size_t)n, 0);
      const int R = 9;
      for(int dz = -R; dz <= R; dz++) for(int dx = -R; dx <= R; dx++){
        if(dx*dx + dz*dz > R*R) continue;
        int x = ox + dx, z = oz + dz;
        if(x < 0 || z < 0 || x >= g.maze.W || z >= g.maze.H) continue;
        if(losClear(g.maze, ox, oz, x, z)) out[g.maze.idx(x, z)] = 1;
      }
      out[g.maze.idx(ox, oz)] = 1;
    };
    int cx = (int)(g.pos.x / CELL), cz = (int)(g.pos.z / CELL);
    std::vector<unsigned char> body, centre, left, right;
    flood(cx, cz, body); centre = body;
    auto cnt = [](const std::vector<unsigned char>& v){ int c = 0; for(unsigned char b : v) c += b ? 1 : 0; return c; };
    auto runLean = [&](float lv, std::vector<unsigned char>& out, int& eyeCell){
      g.lean = lv;
      g.visCellX = g.visCellZ = g.visEyeX = g.visEyeZ = -1;
      g.updateVisibility();
      out = g.visible;
      float off = lv * 0.62f;
      eyeCell = (int)((g.pos.z - std::sin(g.yaw) * off) / CELL) * g.maze.W + (int)((g.pos.x + std::cos(g.yaw) * off) / CELL);
    };
    int ec0 = 0, ecL = 0, ecR = 0;
    runLean(0.0f, centre, ec0);
    runLean(-1.0f, left, ecL);
    runLean(1.0f, right, ecR);
    int lostL = 0, lostR = 0, gainL = 0, gainR = 0;
    for(int i = 0; i < n; i++){
      if(centre[i] && !left[i]) lostL++;
      if(centre[i] && !right[i]) lostR++;
      if(!centre[i] && left[i]) gainL++;
      if(!centre[i] && right[i]) gainR++;
    }
    fprintf(stderr, "verify-peek cull: cell (%d,%d)  cells drawn  centre %d  peek-left %d  peek-right %d\n",
            cx, cz, cnt(centre), cnt(left), cnt(right));
    fprintf(stderr, "verify-peek cull: peek-left loses %d gains %d | peek-right loses %d gains %d\n",
            lostL, gainL, lostR, gainR);
    fprintf(stderr, "verify-peek cull: body-only flood %d cells vs eye-aware %d (peek-left) %d (peek-right)\n",
            cnt(body), cnt(left), cnt(right));
    g.lean = 0.0f;
  }
  return 0;
}
  if(verifyApply){
    g.diffSel = 2; g.startRun(false); g.loadT = 0.0f;
    g.st.resIdx = 1; g.st.volume = 80;
    g.pend = g.st;
    int before = g.st.resIdx;
    g.pend.resIdx = 4; g.pend.volume = 35;                 // what a click in the list does
    int midway = g.st.resIdx, midVol = g.st.volume;         // the live settings must not move yet
    g.applySettings();
    fprintf(stderr, "verify-apply: resolution before %d, after a click %d, after APPLY %d | volume %d -> %d -> %d\n",
            before, midway, g.st.resIdx, 80, midVol, g.st.volume);
    g.st.resIdx = 1; g.saveCfg();
    return 0;
  }
  if(verifyPeekEye){
    // hugging a wall and leaning into it used to put the eye inside the solid cell, and a solid
    // cell is never drawn: you looked straight out of the wall. Measure how often that happens.
    g.diffSel = 2; g.startRun(false); g.loadT = 0.0f;
    int spots = 0, insideRaw = 0, insideCapped = 0;
    for(int z = 1; z + 1 < g.maze.H; z++)
      for(int x = 1; x + 1 < g.maze.W; x++){
        if(g.maze.isWall(x, z)) continue;
        if(!g.maze.isWall(x + 1, z)) continue;          // a wall on the right, +x
        spots++;
        g.pos = Vec3(((float)x + 1.0f) * CELL - 0.40f, 1.62f, ((float)z + 0.5f) * CELL);
        g.yaw = 0.0f; g.pitch = 0.0f; g.hidden = false; g.lean = 1.0f;
        float rx = std::cos(g.yaw), rz = -std::sin(g.yaw);
        float ex = g.pos.x + rx * 0.62f, ez = g.pos.z + rz * 0.62f;
        if(g.maze.isWall((int)(ex / CELL), (int)(ez / CELL))) insideRaw++;
        float t = 0.62f * g.peekRoom();
        ex = g.pos.x + rx * t; ez = g.pos.z + rz * t;
        if(g.maze.isWall((int)(ex / CELL), (int)(ez / CELL))) insideCapped++;
      }
    fprintf(stderr, "verify-peek eye: %d wall-hug spots, eye inside the wall uncapped %d, with the cap %d\n",
            spots, insideRaw, insideCapped);
    g.lean = 0.0f;
    return 0;
  }
  if(verifyPeekNear){
    // The cap above keeps the EYE out of a solid cell, but a cell is three metres wide: the eye
    // can still end up a couple of centimetres from a wall face while technically standing in
    // open space, and anything closer than the near plane is clipped away. A clipped wall is a
    // window straight through it. So measure the real distance from the leaned eye to the
    // nearest wall surface, not just which cell it is in.
    g.diffSel = 2; g.startRun(false); g.loadT = 0.0f;
    auto wallDist = [&](float x, float z){ return g.wallGap(x, z); };
    const float NEAR = 0.06f;
    int spots = 0, underNear = 0, underTen = 0;
    float worst = 1e9f, wx2 = 0, wz2 = 0, wyaw = 0, wlean = 0;
    for(int z = 1; z + 1 < g.maze.H; z++)
      for(int x = 1; x + 1 < g.maze.W; x++){
        if(g.maze.isWall(x, z)) continue;
        bool hug = g.maze.isWall(x + 1, z) || g.maze.isWall(x - 1, z) ||
                   g.maze.isWall(x, z + 1) || g.maze.isWall(x, z - 1);
        if(!hug) continue;
        // as close to the walls as the body is allowed to get, and the middle of the cell
        float px[3] = { ((float)x + 0.5f) * CELL,
                        g.maze.isWall(x + 1, z) ? ((float)x + 1.0f) * CELL - PLAYER_R : ((float)x + 0.5f) * CELL,
                        g.maze.isWall(x - 1, z) ? (float)x * CELL + PLAYER_R : ((float)x + 0.5f) * CELL };
        float pz[3] = { ((float)z + 0.5f) * CELL,
                        g.maze.isWall(x, z + 1) ? ((float)z + 1.0f) * CELL - PLAYER_R : ((float)z + 0.5f) * CELL,
                        g.maze.isWall(x, z - 1) ? (float)z * CELL + PLAYER_R : ((float)z + 0.5f) * CELL };
        for(int a = 0; a < 3; a++)
          for(int b = 0; b < 3; b++){
            g.pos = Vec3(px[a], 1.62f, pz[b]);
            if(g.maze.isWall((int)(g.pos.x / CELL), (int)(g.pos.z / CELL))) continue;
            for(int yi = 0; yi < 8; yi++)
              for(int li = 0; li < 2; li++){
                g.yaw = (float)yi * 0.7853982f;
                g.lean = li ? 1.0f : -1.0f;
                float t = 0.62f * g.peekRoom();
                float ex = g.pos.x + std::cos(g.yaw) * g.lean * t;
                float ez = g.pos.z - std::sin(g.yaw) * g.lean * t;
                float d = wallDist(ex, ez);
                spots++;
                if(d < NEAR) underNear++;
                if(d < 0.10f) underTen++;
                if(d < worst){ worst = d; wx2 = g.pos.x; wz2 = g.pos.z; wyaw = g.yaw; wlean = g.lean; }
              }
          }
      }
    fprintf(stderr, "verify-peek near: %d leaned eye poses, eye closer than the near plane (%.2f m) %d, closer than 0.10 m %d, closest %.3f m at (%.2f,%.2f) yaw %.2f lean %.0f\n",
            spots, NEAR, underNear, underTen, worst, wx2, wz2, wyaw, wlean);
    g.lean = 0.0f;
    return 0;
  }
  if(verifyBob){
    g.diffSel = 2;
    g.startRun(false);
    g.loadT = 0.0f;
    int bx = 1, bz = 1, bw = 0, bh = 0;
    for(auto& r : g.maze.rooms) if(r.w * r.h > bw * bh){ bx = r.x; bz = r.z; bw = r.w; bh = r.h; }
    auto place = [&](){
      g.pos = Vec3((bx + bw * 0.5f) * CELL, 1.62f, (bz + bh * 0.5f) * CELL);
      g.eyeY = 1.62f; g.yaw = 0.0f; g.pitch = 0.0f; g.vy = 0.0f;
      g.bobY = g.bobX = g.bobRoll = 0.0f; g.bobPhase = 0.0f; g.landDip = g.landVel = 0.0f;
      g.lean = 0.0f;
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      for(int k = 0; k < 512; k++) p->in.pressed[k] = false;
    };
    // walk a slow circle inside the biggest hall so the stride never stops against a wall
    auto walk = [&](const char* name, bool crouch, bool run, float secs){
      place();
      p->in.down[g.st.keys[A_FWD]] = true;
      if(crouch) p->in.down[g.st.keys[A_CROUCH]] = true;
      if(run) p->in.down[g.st.keys[A_RUN]] = true;
      float mnY = 1e9f, mxY = -1e9f, mnX = 1e9f, mxX = -1e9f, mnR = 1e9f, mxR = -1e9f;
      for(int i = 0; i < (int)(secs / 0.016f); i++){
        g.yaw += 0.016f * 1.05f;
        g.updatePlayer(0.016f);
        mnY = std::min(mnY, g.bobY); mxY = std::max(mxY, g.bobY);
        mnX = std::min(mnX, g.bobX); mxX = std::max(mxX, g.bobX);
        mnR = std::min(mnR, g.bobRoll); mxR = std::max(mxR, g.bobRoll);
      }
      fprintf(stderr, "verify-bob %s: bobY %.1f..%.1f mm  sway %.1f..%.1f mm  roll %.2f..%.2f deg\n",
              name, mnY * 1000.0f, mxY * 1000.0f, mnX * 1000.0f, mxX * 1000.0f, mnR * 57.3f, mxR * 57.3f);
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
    };
    walk("crouch", true, false, 2.0f);
    walk("walk", false, false, 2.0f);
    walk("run", false, true, 2.0f);
    // jump: peak height, then the landing dip and its one rebound
    place();
    p->in.pressed[g.st.keys[A_JUMP]] = true;
    g.updatePlayer(0.016f);
    p->in.pressed[g.st.keys[A_JUMP]] = false;
    float peak = g.pos.y, dipMin = 0.0f, dipMax = 0.0f;
    for(int i = 0; i < 200; i++){
      g.updatePlayer(0.016f);
      peak = std::max(peak, g.pos.y);
      dipMin = std::min(dipMin, g.landDip); dipMax = std::max(dipMax, g.landDip);
    }
    fprintf(stderr, "verify-bob jump: peak %.2f m  landing dip %.0f mm  rebound %.0f mm\n",
            peak, dipMin * 1000.0f, dipMax * 1000.0f);
    // peek: the lean, how far the camera slides and how far it rolls
    place();
    p->in.down[g.st.keys[A_PEEK_R]] = true;
    float leanMn = 0.0f, leanMx = 0.0f;
    for(int i = 0; i < 120; i++){ g.updatePlayer(0.016f); leanMn = std::min(leanMn, g.lean); leanMx = std::max(leanMx, g.lean); }
    fprintf(stderr, "verify-bob peek: lean %.2f..%.2f  camera slides %.0f mm  rolls %.2f deg\n",
            leanMn, leanMx, leanMx * 0.62f * 1000.0f, leanMx * 0.10f * 57.3f);
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    return 0;
  }
  if(verifySeed){
    // the world must be a pure function of the seed, or two machines cannot build the same run
    auto worldHash = [&](uint32_t seed) -> unsigned long long {
      g.buildWorld(seed);
      unsigned long long h = 1469598103934665603ull;
      auto mix = [&](unsigned long long v){ h ^= v; h *= 1099511628211ull; };
      mix(gridHash(g.maze));
      for(auto& k : g.maze.keyCells) mix((unsigned long long)k);
      for(auto& m : g.maze.monsterCells) mix((unsigned long long)m);
      for(auto& r : g.roomItems){ mix((unsigned long long)(int)(r.x * 100.0f)); mix((unsigned long long)(int)(r.z * 100.0f)); mix((unsigned long long)r.kind); mix((unsigned long long)r.type); }
      for(auto& m : g.monsters){ mix((unsigned long long)(int)(m.x * 100.0f)); mix((unsigned long long)(int)(m.z * 100.0f)); mix((unsigned long long)m.kind); }
      return h;
    };
    unsigned long long a = worldHash(777001u), b = worldHash(777001u), c = worldHash(777002u);
    int items = (int)g.roomItems.size();
    fprintf(stderr, "verify-seed: seed 777001 twice: %016llx / %016llx same=%s | seed 777002: %016llx differs=%s | roomItems=%d hunters=%d\n",
            a, b, a == b ? "YES" : "NO", c, a != c ? "YES" : "NO", items, (int)g.monsters.size());
    return 0;
  }
  if(netSessionSecs > 0.0){
    // two-player session: the host runs the world, the client receives it and sends its own body
    g.netRoom = netRoom;
    if(netHostPort > 0){
      g.netIsHost = true;
      if(!haveSeed){ g.runSeed = 424242u; g.buildWorld(424242u); }
      g.startRun(true); g.loadT = 0.0f;
      g.netBuildHash = g.netWorldHash();
      g.netWorldSeed = g.runSeed; g.netWorldDiff = g.diffSel;
      fprintf(stderr, "net: hosting room '%s' seed %u diff %d\n", g.netRoom.c_str(), g.netWorldSeed, g.netWorldDiff);
    }
    if(!netConnectTo.empty()) g.netIsClient = true;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    p->in.down[g.st.keys[A_FWD]] = true;                        // scripted walk so movement shows
    double t0 = netNow();
    double lastTryT = netNow();
    float lastPX = g.pos.x, lastPZ = g.pos.z;
    int sessFrame = 0;
    while(netNow() - t0 < netSessionSecs){
      if(netOn) netSrv.poll();
      netCli.poll();
      if(netSelftest && shot.empty() && g.netWelcomed > 0 && g.netSnapsRecv > 5 && netNow() - t0 > 1.5) break;   // success does not need the full window
      if(g.netIsClient && g.netWelcomed == 0 && !netCli.open && !netCli.connecting && !netCli.resolving && netNow() - lastTryT > 4.0){
        lastTryT = netNow();
        fprintf(stderr, "net: retry connect (%s)\n", netCli.status.c_str());
        netCli.connectToUrl(netConnectTo.c_str());
      }
      bool walking = (netWalkSecs <= 0.0) || ((double)sessFrame / 60.0 < netWalkSecs);
      if(walking){ g.yaw += 0.9f / 60.0f; g.aimYaw = g.yaw; }    // sweep the heading so the walk slides along walls
      if(!shot.empty() && !g.remotes.empty()){
        // capture: stand still and face the other player
        float dx = g.remotes[0].x - g.pos.x, dz = g.remotes[0].z - g.pos.z;
        g.yaw = g.aimYaw = std::atan2(-dx, -dz);                 // yaw eases toward aimYaw, so set both
        g.pitch = g.aimPitch = 0.02f;
        walking = false;
      }
      p->in.down[g.st.keys[A_FWD]] = walking;
      g.updatePlayer(1.0f / 60.0f);
      {
        float dx = g.pos.x - lastPX, dz = g.pos.z - lastPZ;
        g.netMyTravelled += std::sqrt(dx * dx + dz * dz);
        lastPX = g.pos.x; lastPZ = g.pos.z;
      }
      g.updateGame(1.0f / 60.0f);
      if(g.state != 1 && !g.netCaughtFlag && g.netWins == 0) g.state = 1;   // keep the session running unless the host ended it
      static bool nearPlaced = false;
      if(g.netIsHost && netNearHunter > 0.0f && !nearPlaced && sessFrame >= 150 && !g.remotes.empty() && !g.monsters.empty()){
        nearPlaced = true;
        g.remotes[0].x = g.monsters[0].x + netNearHunter; g.remotes[0].z = g.monsters[0].z;
        fprintf(stderr, "net-near-hunter: player 1 at %.1f m from hunter 0\n", netNearHunter);
      }
      if(g.netIsHost && netWinTest && sessFrame == 200 && g.state == 1){ g.state = 4; g.endSel = 0; g.audio.win(); fprintf(stderr, "net-win: host ended the run as won\n"); }
      if(g.netIsClient && netEffectTest && (sessFrame == 200 || sessFrame == 240)){
        std::vector<unsigned char> b;
        netPut8(b, NET_C_USE); netPut8(b, sessFrame == 200 ? 4u : 5u); netPut32(b, 0);
        if(g_netCli) g_netCli->send(b.data(), b.size());
        g.netUsesSent++;
        fprintf(stderr, "net-effect: asking for the %s\n", sessFrame == 200 ? "flash" : "bottle");
      }
      if(g.netIsHost && netCatchTest && !g.remotes.empty() && !g.monsters.empty() && sessFrame == 400){
        g.remotes[0].x = g.monsters[0].x + 0.3f; g.remotes[0].z = g.monsters[0].z;
        fprintf(stderr, "net-catch: player 1 stood in front of hunter 0 at %.2f,%.2f\n", g.monsters[0].x, g.monsters[0].z);
      }
      if(g.netIsHost && netStageTest && !g.remotes.empty()){
        // test hook: stand the joining body at the three places the request test uses
        if(sessFrame == 200){
          int best = -1;
          for(int q = 0; q < (int)g.roomItems.size(); q++) if(g.roomItems[q].kind >= 0 && !g.roomItems[q].taken){ best = q; break; }
          if(best >= 0){ g.remotes[0].x = g.roomItems[best].x + 1.2f; g.remotes[0].z = g.roomItems[best].z;
            fprintf(stderr, "net-place: player beside item drawer %d\n", best); }
        } else if(sessFrame == 400 && !g.keys.empty()){
          g.remotes[0].x = g.keys[0].x + 1.0f; g.remotes[0].z = g.keys[0].z;
          fprintf(stderr, "net-place: player beside key 0\n");
        } else if(sessFrame == 600){
          g.remotes[0].x = g.doorX + 1.0f; g.remotes[0].z = g.doorZ;
          g.remotes[0].invKeys = g.keysNeeded;      // test hook: the earlier pickups are proven above
          fprintf(stderr, "net-place: player beside the door carrying %d keys\n", g.keysNeeded);
        }
      }
      if(g.netIsHost && netPlace >= 0 && sessFrame == 200 && !g.remotes.empty() && netPlace < (int)g.roomItems.size()){
        // test hook: stand the joining player beside that drawer so the request has a real range to pass
        g.remotes[0].x = g.roomItems[netPlace].x + 1.2f;
        g.remotes[0].z = g.roomItems[netPlace].z;
        fprintf(stderr, "net-place: player %d beside drawer %d at %.2f,%.2f\n", g.remotes[0].id, netPlace, g.remotes[0].x, g.remotes[0].z);
      }
      if(g.netIsClient && netUseTest && sessFrame == 120){
        // one request that must be refused (a drawer across the maze) and one that must be accepted
        g.netUsesSent++;
        { std::vector<unsigned char> b; netPut8(b, NET_C_USE); netPut8(b, 2); netPut32(b, 0);
          if(g_netCli) g_netCli->send(b.data(), b.size()); }
        int best = -1; float bd = 1e9f;
        for(int q = 0; q < (int)g.roomItems.size(); q++){
          if(g.roomItems[q].taken || g.roomItems[q].open || g.roomItems[q].kind < 0) continue;
          float dx = g.roomItems[q].x - g.pos.x, dz = g.roomItems[q].z - g.pos.z;
          float dd = dx * dx + dz * dz;
          if(dd < bd){ bd = dd; best = q; }
        }
        if(best >= 0){ std::vector<unsigned char> b; netPut8(b, NET_C_USE); netPut8(b, 2); netPut32(b, (unsigned)best);
          if(g_netCli) g_netCli->send(b.data(), b.size()); g.netUsesSent++;
          fprintf(stderr, "net-use: asking for drawer %d at %.2f m\n", best, std::sqrt(bd)); }
      }
      if(g.netIsClient && netUseTest && (sessFrame == 300 || (sessFrame >= 500 && sessFrame <= 760 && (sessFrame % 10) == 0))){
        std::vector<unsigned char> b;
        if(sessFrame == 300){ netPut8(b, NET_C_USE); netPut8(b, 1); netPut32(b, 0); }        // take key 0
        else { netPut8(b, NET_C_USE); netPut8(b, 3); netPut32(b, 0); }                       // put a key in the lock
        if(g_netCli) g_netCli->send(b.data(), b.size());
        g.netUsesSent++;
        fprintf(stderr, "net-use: asking %s\n", sessFrame == 300 ? "for key 0" : "to turn a key in the lock");
      }
      if(g.netIsHost && netPoke >= 0 && sessFrame == 90 && netPoke < (int)g.roomItems.size()){
        // the host is the one that decides: a drawer is searched, a key goes in the lock, the door opens
        g.roomItems[netPoke].taken = true;
        g.roomItems[netPoke].open = true;
        if(!g.keys.empty()) g.keys[0].taken = true;
        g.doorOpen = true;
        fprintf(stderr, "net-poke: host searched item %d, took key 0, opened the door\n", netPoke);
      }
      if(netShotRemote){ g.pitch = -0.26f; }                    // photo: tip the view down so his feet are in frame
      if(g_photoYaw != 0.0f){ static float ybase = 1e9f; if(ybase > 1e8f) ybase = g.yaw;
        g.yaw = ybase + g_photoYaw * 0.0174533f; g.aimYaw = g.yaw; }
      if(g_darkShot){ g.torchOn = false; }                       // photo: the corridor really is unlit
      if(netNoDevice){ g.mapOpen = false; g.devAnim = 0.0f; }
      if(g_forceMap){ g.mapOpen = true; g.devAnim = 1.0f; }
      if(netShotRemote && g.netIsHost && !g.remotes.empty()){
        // photo hook: stand the remote ahead and to the right of the camera, facing it, in open floor
        float fx = -std::sin(g.yaw), fz = -std::cos(g.yaw);     // camera forward
        float rx = -fz, rz = fx;                                 // camera right
        const float angs[4] = { 0.14f, -0.14f, 0.30f, -0.30f };   // square to the torch, clear of the slot bar
        const float distNear[3] = { 2.60f, 2.20f, 3.40f };
        const float distFar[3]  = { 6.20f, 7.60f, 4.80f };   // --map: a few cells apart, so his patch reaches past mine
        const float* dist = g_forceMap ? distFar : distNear;
        bool placed = false;
        if(g_forceMap){
          // --map proof: two patch-widths out, so a band of cells exists only in his patch. No line of
          // sight needed: the map does not care whether the camera can see him.
          int hx = (int)(g.pos.x / CELL), hz = (int)(g.pos.z / CELL);
          for(int off = 22; off <= 28 && !placed; off++)
            for(int sz = -3; sz <= 3 && !placed; sz++){
              int tx = hx + off, tz = hz + sz;
              if(tx < 0 || tz < 0 || tx >= g.maze.W || tz >= g.maze.H) continue;
              if(g.maze.isWall(tx, tz)) continue;
              g.remotes[0].x = (tx + 0.5f) * CELL; g.remotes[0].z = (tz + 0.5f) * CELL;
              g.remotes[0].yaw = g.yaw + 3.14159265f;
              g.remotes[0].flags &= ~1u;
              placed = true;
              fprintf(stderr, "map-shot: friend pinned at cell %d,%d (mine %d,%d, %d cells out)\n", tx, tz, hx, hz, off);
            }
        }
        for(int ai = 0; ai < 4 && !placed; ai++)
          for(int di = 0; di < 3 && !placed; di++){
            float ca = std::cos(angs[ai]), sa = std::sin(angs[ai]);
            float px = g.pos.x + (fx * ca + rx * sa) * dist[di];
            float pz = g.pos.z + (fz * ca + rz * sa) * dist[di];
            if(g.maze.isWall((int)(px / CELL), (int)(pz / CELL))) continue;
            if(!g.seesPoint(px, pz, 34.0f)) continue;
            {   // open floor all round him, so no wall corner cuts the photo in half
              int cx = (int)(px / CELL), cz = (int)(pz / CELL);
              if(g.maze.isWall(cx+1,cz) || g.maze.isWall(cx-1,cz) || g.maze.isWall(cx,cz+1) || g.maze.isWall(cx,cz-1)) continue;
            }
            {   // a wall corner between camera and friend cuts him in half: reject that ray
              bool clear = true;
              for(int fi = 1; fi <= 3; fi++){
                float f2 = fi * 0.25f;
                float qx = g.pos.x + (px - g.pos.x) * f2, qz = g.pos.z + (pz - g.pos.z) * f2;
                if(g.maze.isWall((int)(qx / CELL), (int)(qz / CELL))) clear = false;
              }
              if(!clear) continue;
            }
            g.remotes[0].x = px; g.remotes[0].z = pz;
            g.remotes[0].yaw = g.yaw + 3.14159265f;              // face the camera
            g.remotes[0].flags &= ~1u;                           // stand still: idle pose
            placed = true;
          }
        if(!placed){ g.remotes[0].x = g.pos.x + fx * 2.2f; g.remotes[0].z = g.pos.z + fz * 2.2f; g.remotes[0].yaw = g.yaw + 3.14159265f; }
        // --remote-away: his true facing is straight away from the camera, so a 180 error shows his face
        if(g_remoteAway){ g.remotes[0].yaw = g.yaw; g.remotes[0].flags &= ~1u; }
      }
      g.loadT = 0.0f;                                           // no loading splash: the world is up
      // the session is a 60 Hz tick; a surfaceless render every 10th frame keeps the timing honest
      bool capFrame = !shot.empty() && !g.remotes.empty() && sessFrame >= 210;
      if(capFrame){
        // the multi-pass frame needs a few consecutive draws before it is a picture, not a black buffer
        for(int k = 0; k < 40; k++){
          p->beginFrame(); g.render();
          if(k == 39){
            p->screenshot(shot.c_str());
            float rdx = g.remotes.empty() ? 0.0f : g.remotes[0].x - g.pos.x;
            float rdz = g.remotes.empty() ? 0.0f : g.remotes[0].z - g.pos.z;
            if(g.skelFriend.ok){
              float mnx=1e9f,mny=1e9f,mnz=1e9f,mxx=-1e9f,mxy=-1e9f,mxz=-1e9f;
              for(int v=0;v<g.skelFriend.vertCount;v++){ const float* q=&g.skelFriend.buf[(size_t)v*11];
                if(q[0]<mnx)mnx=q[0]; if(q[1]<mny)mny=q[1]; if(q[2]<mnz)mnz=q[2];
                if(q[0]>mxx)mxx=q[0]; if(q[1]>mxy)mxy=q[1]; if(q[2]>mxz)mxz=q[2]; }
              fprintf(stderr, "friend bbox x=%.2f..%.2f y=%.2f..%.2f z=%.2f..%.2f\n", mnx,mxx,mny,mxy,mnz,mxz);
            }
            fprintf(stderr, "net-shot: %s at frame %d pos=%.2f,%.2f yaw=%.2f aimYaw=%.2f pitch=%.2f fwd=%.2f,%.2f cell=%d,%d remote=%.2f,%.2f cell=%d,%d dist=%.2f los=%d\n",
                    shot.c_str(), sessFrame, g.pos.x, g.pos.z, g.yaw, g.aimYaw, g.pitch,
                    -std::sin(g.yaw), -std::cos(g.yaw), (int)(g.pos.x / CELL), (int)(g.pos.z / CELL),
                    g.remotes.empty() ? 0.0f : g.remotes[0].x, g.remotes.empty() ? 0.0f : g.remotes[0].z,
                    g.remotes.empty() ? -1 : (int)(g.remotes[0].x / CELL), g.remotes.empty() ? -1 : (int)(g.remotes[0].z / CELL),
                    std::sqrt(rdx * rdx + rdz * rdz), g.remotes.empty() ? 0 : (g.seesPoint(g.remotes[0].x, g.remotes[0].z, 34.0f) ? 1 : 0));
          }
          p->endFrame();
        }
      } else if((sessFrame % 10) == 0){ p->beginFrame(); g.render(); p->endFrame(); }
      sessFrame++;
      struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 8000000;  // ~60 Hz
      nanosleep(&ts, nullptr);
    }
    unsigned long long wh = 1469598103934665603ull;
    wh = netHashBytes(wh, g.maze.grid.data(), g.maze.grid.size());
    for(auto& r : g.roomItems){ float v[2] = { r.x, r.z }; wh = netHashBytes(wh, v, sizeof v); }
    if(g.netIsHost){
      float rx = 0, rz = 0; int rid = -1;
      if(!g.remotes.empty()){ rx = g.remotes[0].x; rz = g.remotes[0].z; rid = g.remotes[0].id; }
      fprintf(stderr, "net-session host: maze=%dx%d spawn=%d,%d gridHash=%016llx itemHash=%016llx monsterHash=%016llx\n",
              g.maze.W, g.maze.H, g.maze.spawnX, g.maze.spawnZ, (unsigned long long)gridHash(g.maze), g.netItemHash(), g.netMonsterHash());
      int itk = 0; for(auto& q : g.roomItems) if(q.taken) itk++;
      int ktk = 0; for(auto& q : g.keys) if(q.taken) ktk++;
      fprintf(stderr, "net-session host: state itemsTaken=%d keysInPack=%d lock=%d/%d door=%d uses ok=%d refused=%d grants=%d caught=%d cansSpawned=%d blinded=%d\n", itk, ktk, g.keysTaken, g.keysNeeded, (int)g.doorOpen, g.netUsesOk, g.netUsesRefused, g.netGrants, g.netCaught, g.netCans, g.netBlinded);
      fprintf(stderr, "net-session host: seconds=%.1f welcomed=%d clients=%d snapsSent=%d lastTick=%u hunters=%d items=%d buildHash=%016llx worldHash=%016llx remoteId=%d remotePos=%.2f,%.2f remoteTravelled=%.2f m hostTravelled=%.2f m hostPos=%.2f,%.2f\n",
              netSessionSecs, g.netWelcomed, netSrv.clientCount(), g.netSnapsSent, g.netTick, (int)g.monsters.size(), (int)g.roomItems.size(), g.netBuildHash, wh, rid, rx, rz, g.netRemoteTravelled, g.netMyTravelled, g.pos.x, g.pos.z);
    }
    if(g.netIsClient){
      fprintf(stderr, "net-session client: maze=%dx%d spawn=%d,%d gridHash=%016llx itemHash=%016llx monsterHash=%016llx\n",
              g.maze.W, g.maze.H, g.maze.spawnX, g.maze.spawnZ, (unsigned long long)gridHash(g.maze), g.netItemHash(), g.netMonsterHash());
      int itk = 0; for(auto& q : g.roomItems) if(q.taken) itk++;
      int ktk = 0; for(auto& q : g.keys) if(q.taken) ktk++;
      fprintf(stderr, "net-session client: state itemsTaken=%d keysInPack=%d lock=%d/%d door=%d usesSent=%d grants=%d pack=%d,%d,%d,%d caught=%d wins=%d state=%d\n", itk, ktk, g.keysTaken, g.keysNeeded, (int)g.doorOpen, g.netUsesSent, g.netGrants, g.inv[0], g.inv[1], g.inv[2], g.inv[3], g.netCaught, g.netWins, g.state);
      fprintf(stderr, "net-session client: seconds=%.1f welcomed=%d snapsRecv=%d lastTick=%u hunters=%d items=%d buildHash=%016llx worldHash=%016llx myPos=%.2f,%.2f myTravelled=%.2f m remotes=%d hostBodyTravelledSeen=%.2f m hostBodyPos=%.2f,%.2f\n",
              netSessionSecs, g.netWelcomed, g.netSnapsRecv, g.netTick, (int)g.monsters.size(), (int)g.roomItems.size(), g.netBuildHash, wh, g.pos.x, g.pos.z, g.netMyTravelled, (int)g.remotes.size(),
              (double)g.netSeenRemoteTravelled, g.remotes.empty() ? 0.0f : g.remotes[0].x, g.remotes.empty() ? 0.0f : g.remotes[0].z);
    }
    if(netSelftest){
      // what a stranger can reach, and why not when they cannot: the verdict, whether the port was
      // bound, whether the game's own server answered locally, and the raw exchange with the edge
      bool ok = g.netWelcomed > 0 && g.netSnapsRecv > 0;
      const bool listening = netLocalListening(netCheckPort);
      int lcode = 0; std::string lline = "-";
      if(netCheckPort > 0) netLocalProbe(netCheckPort, lcode, lline);
      std::string diag = netCli.firstDiag.empty() ? netCli.describe() : netCli.firstDiag;
      char l1[1024], l2[160], l3[512];
      snprintf(l1, sizeof l1, "SELFTEST %s url=%s welcomed=%d snaps=%d hash=%016llx tls=%s status=%s\n",
               ok ? "OK" : "FAILED", netConnectTo.c_str(), g.netWelcomed, g.netSnapsRecv,
               (unsigned long long)wh, netCli.tlsInfo.empty() ? "none" : netCli.tlsInfo.c_str(), netCli.status.c_str());
      snprintf(l2, sizeof l2, "SELFTEST LOCALHOST port=%d listening=%s\n", netCheckPort, listening ? "yes" : "no");
      snprintf(l3, sizeof l3, "SELFTEST LOCALWS port=%d answered=%s code=%d line=%s\n", netCheckPort, lcode ? "yes" : "no", lcode, lline.c_str());
      // three different problems, three different next steps - the wording has to say which one
      std::string kind = netCli.lastKind.empty() ? netCli.failKind : netCli.lastKind;
      if(kind.empty() && netCli.firstDiag.find("cannot resolve") != std::string::npos) kind = "resolve";
      std::string verdict;
      if(ok) verdict = "the tunnel is open and the game answered";
      else if(kind == "resolve") verdict = "the ADDRESS did not resolve - a DNS problem, not the game and not the tunnel";
      else if(kind == "connect") verdict = "could not connect to the address at all - nothing answered on that port";
      else if(kind == "refused") verdict = "the TUNNEL refused the connection" + (netCli.httpCode ? (" (the edge said " + std::to_string(netCli.httpCode) + ")") : std::string());
      else if(kind == "noreply") verdict = "the tunnel was OPEN but the GAME did not answer";
      else verdict = "no answer and no reason recorded";
      char l4[512];
      snprintf(l4, sizeof l4, "SELFTEST VERDICT %s\n", verdict.c_str());
      fprintf(stderr, "%s%s", l1, l4);
      if(netCheckPort > 0) fprintf(stderr, "%s%s", l2, l3);
      fprintf(stderr, "SELFTEST DETAIL %s\n", diag.c_str());
      FILE* sf = fopen("selftest.txt", "a");
      if(sf){
        fputs(l1, sf);
        fputs(l4, sf);
        if(netCheckPort > 0){ fputs(l2, sf); fputs(l3, sf); }
        fprintf(sf, "SELFTEST DETAIL %s\n", diag.c_str());
        fclose(sf);
      }
    }
    netSrv.closeAll();
    netCli.close();
    return 0;
  }
  if(netbenchFrames > 0){
    // the whole loop with the transport running: net poll + updateGame + render, one fixed seed
    g.diffSel = 2;
    if(!haveSeed){ g.runSeed = 424242u; g.buildWorld(424242u); }
    g.startRun(true); g.loadT = 0.0f;
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    for(int k = 0; k < 3; k++) p->in.mousePressed[k] = false;
    std::vector<double> ms;
    ms.reserve((size_t)netbenchFrames);
    int maxClients = 0;
    for(int i = 0; i < netbenchFrames; i++){
      if(g.state != 1){ g.state = 1; g.pos = Vec3((g.maze.spawnX + 0.5f) * CELL, 1.62f, (g.maze.spawnZ + 0.5f) * CELL); }
      double t0 = netNow();
      if(netOn){
        netSrv.poll();
        for(auto& c : netSrv.conns){
          netMsgsIn += (unsigned long long)c.inbox.size();
          for(auto& m : c.inbox) netBytesIn += (unsigned long long)m.size();
          c.inbox.clear();
        }
        if(netSrv.clientCount() > maxClients) maxClients = netSrv.clientCount();
      }
      netCli.poll();
      while(!netCli.inbox.empty()) netCli.inbox.clear();
      g.updateGame(1.0f / 60.0f);
      p->beginFrame();
      if(!netSelftest) g.render();          // the check needs no pixels, and a second renderer costs the host frames
      p->endFrame();
      ms.push_back((netNow() - t0) * 1000.0);
    }
    glFinish();
    std::vector<double> sorted = ms;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0; for(double v : ms) sum += v;
    double mean = ms.empty() ? 0.0 : sum / (double)ms.size();
    double p50 = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
    double p99 = sorted.empty() ? 0.0 : sorted[(size_t)((double)sorted.size() * 0.99) < sorted.size() ? (size_t)((double)sorted.size() * 0.99) : sorted.size() - 1];
    double mx = sorted.empty() ? 0.0 : sorted.back();
    fprintf(stderr, "netbench: frames=%d clients_max=%d mean=%.2f ms p50=%.2f p99=%.2f max=%.2f | msgsIn=%llu bytesIn=%llu netPollMean=%.4f ms netPollWorst=%.4f ms\n",
            netbenchFrames, maxClients, mean, p50, p99, mx, netMsgsIn, netBytesIn,
            netSrv.lastPollMs, netSrv.worstPollMs);
    netSrv.closeAll();
    return 0;
  }
  if(benchFrames > 0){
    // frame-time bench: render the current state N times and report the mean
    for(int i = 0; i < 8; i++){ p->beginFrame(); g.render(); p->endFrame(); }
    glFinish();
    int vc = 0;
    for(size_t i = 0; i < g.visible.size(); i++) if(g.visible[i]) vc++;
    double t0 = (double)clock() / (double)CLOCKS_PER_SEC;
    for(int i = 0; i < benchFrames; i++){ p->beginFrame(); g.render(); p->endFrame(); }
    glFinish();
    double ms = ((double)clock() / (double)CLOCKS_PER_SEC - t0) * 1000.0 / (double)benchFrames;
    fprintf(stderr, "bench: state=%d frames=%d mean=%.2f ms drawnChunks=%d/%d visibleCells=%d uiVerts=%zu\n",
            g.state, benchFrames, ms, g.drawnChunks, g.totalChunks, vc, g.ui.totalVerts);
    return 0;
  }
  if(p->headless() && frames <= 0) frames = 4;
  int frame = 0;
  while(p->alive()){
#ifndef MAZE_GLES2
    upd::tick();          // prunes the update backups once the new build has proved it starts
#endif
#ifdef MAZE_GLES2
    // the on-screen buttons write whatever key the game is bound to, so the table goes in before the
    // touch events for this frame are read
    for(int a = 0; a < A_COUNT; a++) p->in.keyForAction[a] = g.st.keys[a];
#endif
    p->beginFrame();
    if(mouseAt){ p->in.mx = mousePX; p->in.my = mousePY; }
    if(clickAt && frame == 2) p->in.mousePressed[0] = true;
    if(touchAction >= 0 && frame == 3){ p->in.actPressed[touchAction] = true; p->in.actDown[touchAction] = true; }
    if(holdShot && frame >= 2) p->in.mouse[0] = true;
    if(click2At && frame == 5){ p->in.mx = click2PX; p->in.my = click2PY; p->in.mousePressed[0] = true; }
    if(p->in.pressed[KEY_F11] || (p->in.down[KEY_LALT] && p->in.pressed[KEY_ENTER])){
      p->setFullscreen(!p->fullscreen());
      g.st.full = p->fullscreen();
      g.saveCfg();
      p->in.pressed[KEY_ENTER] = false;
    }
    if(g.state == 0){
#ifndef MAZE_GLES2
      if(g.updPanel) g.updatePanelInput();
      else if(p->in.pressed[KEY_U] && upd::available()) g.updPanel = true;
      // while the panel is up the menu behind it takes no input. No `continue` here: that would skip
      // the rest of the frame, including the present, and the window would freeze.
      if(!g.updPanel){
#endif
      if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.menuSel = (g.menuSel + 1) % 4;
      if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.menuSel = (g.menuSel + 3) % 4;
      if(p->in.pressed[KEY_ENTER]){
        if(g.menuSel == 0){
          g.modeSel = 0;
          if(!g.st.setupDone){ g.setupMode = true; g.setupStep = 0; g.setTab = 0; g.setRow = 0; g.rebindAction = -1; g.pend = g.st; g.settingsInit = true; g.settingsReturn = 9; g.state = 6; }
          else g.state = 9;
        }
        else if(g.menuSel == 1){ g.onlineSel = 0; g.onlineMsg.clear(); g.state = 20; }
        else if(g.menuSel == 2){ g.setTab = 0; g.setRow = 0; g.rebindAction = -1; g.settingsReturn = 0; g.state = 6; }
        else if(!p->headless()) break;
      }
      if(p->in.pressed[KEY_F1]) g.goScreen(8, true);
      if(p->in.pressed[KEY_ESC] && !p->headless()) break;
#ifndef MAZE_GLES2
      }
#endif
    } else if(g.state == 20 || g.state == 21 || g.state == 22){
      if(g_typeText && frame >= 20){ p->in.textIn += g_typeText; g_typeText = nullptr; }
      g.onlineInput();
      if(g.netIsHost || g.netIsClient) g.netStep(p->dt);   // serve and answer while the menu is up
      if(g_onlineAuto){
        static int aw = 0; aw++;
        static double walkT0 = -1.0;
        if(g.state == 1 && walkT0 < 0.0) walkT0 = netNow();
        if(g.state == 1 && g_walkSecs > 0.0f && netNow() - walkT0 < g_walkSecs)
          p->in.down[g.st.keys[A_FWD]] = true;
        static double upT = 0.0;
        if(g.state == 21 && g.tunnelState == 2 && upT == 0.0) upT = netNow();
        if(aw > 60){
          if(g.state == 21 && g.tunnelState == 2 && netNow() - upT >= g_autoDelay) g.startHostSession();
          else if(g.state == 22 && !g.joinAddr.empty() && !g.joining) g.startJoinSession();
        }
      }
    } else if(g.state == 23){
#ifdef MAZE_GLES2
      g.layoutEditorInput();
#endif
    } else if(g.state == 6){
      g.settingsInput();
    } else if(g.state == 8){
      if(p->in.pressed[KEY_ESC] || p->in.pressed[KEY_ENTER]) g.goScreen(0, false);
    } else if(g.state == 9){
      if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D] || p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.modeSel = 1;
      if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A] || p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.modeSel = 0;
      if(p->in.pressed[KEY_ENTER] && g.modeSel == 0){ g.buildPreview(); }
      if(p->in.pressed[KEY_ESC]) g.state = 0;
    } else if(g.state == 3){
      if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D]) g.diffSel = (g.diffSel + 1) % 6;
      if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A]) g.diffSel = (g.diffSel + 5) % 6;
      if(p->in.pressed[KEY_ENTER]) g.startRun(true);
      if(p->in.pressed[KEY_R]) g.buildPreview();          // regenerate the layout
      if(p->in.pressed[KEY_ESC]) g.goScreen(9, false);
    } else if(g.state == 1){
      // the paper map is an overlay, not a pause: TAB folds it out and you keep playing
      if(g.aPressed(A_DEVICE) && !g.noteOpen) g.mapOpen = !g.mapOpen;
      // ESC pauses whether or not the device is up; it also puts the device away on the way
      if(p->in.pressed[KEY_ESC]) g.mapOpen = false;
      if(g.noteOpen){
        if(p->in.pressed[KEY_ESC] || p->in.pressed[KEY_E] || p->in.pressed[KEY_ENTER]) g.noteOpen = false;
      } else {
      if(crouchHold) p->in.down[g.st.keys[A_CROUCH]] = true;
      if((inVent || encounterShot) && !g.vents.empty()){
        g.hidden = true; g.hideX = g.vents[0].x; g.hideZ = g.vents[0].z;
        g.pos.x = g.hideX; g.pos.z = g.hideZ; g.eyeY = 1.18f; g.pos.y = 1.18f;
      }
      g.updatePlayer((float)p->dt);
      g.updateGame((float)p->dt);
      if(g.aPressed(A_PAUSE)) g.state = 2;
      }
    } else if(g.state == 12){
      // the cutscene: any key, any mouse button or ESC skips it and drops into the maze
      bool anyKey = false;
      for(int c = 0; c < 512; c++) if(p->in.pressed[c]){ anyKey = true; break; }
      bool anyMouse = p->in.mousePressed[0] || p->in.mousePressed[1] || p->in.mousePressed[2];
      if(anyKey || anyMouse) g.intro.skip();
      g.updateCutscene((float)p->dt);
    } else if(g.state == 2){
      if(g.aPressed(A_PAUSE)) g.state = 1;
      else {
        if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.pauseSel = (g.pauseSel + 1) % 4;
        if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.pauseSel = (g.pauseSel + 3) % 4;
        if(p->in.pressed[KEY_ENTER]){
          if(g.pauseSel == 0) g.state = 1;
          else if(g.pauseSel == 1){ g.setTab = 0; g.setRow = 0; g.rebindAction = -1; g.settingsReturn = 2; g.state = 6; }
          else if(g.pauseSel == 2) g.startRun(false);
          else g.state = 0;
        }
      }
    } else if(g.state == 4 || g.state == 5){
      if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S] || p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.endSel = (g.endSel + 1) % 2;
      if(p->in.pressed[KEY_ENTER]){
        if(g.endSel == 0) g.startRun(false);
        else g.state = 0;
      }
      if(p->in.pressed[KEY_ESC]) g.state = 0;
    }
    {
      bool playing = (g.state == 1 || g.state == 2);
      bool paper = g.noteOpen;
      p->setCursorVisible(!playing || paper || g.state == 2);
    }
    if(netOn || g.netIsHost) netSrv.poll();  // fill the inboxes before the game reads them
    netCli.poll();
    if(g.tunnel) g.tunnelPoll();             // in every state: an unread pipe stops the tunnel dead
    if(g.state == 22 && g.joining){
      // the join screen stays up until the other side answers, and says why when it does not
      if(g.netWelcomed > 0){
        g.joining = false;
        g.startRun(false);
        g.state = 1;
      } else {
        std::string why;
        if(netCli.failed && !netCli.connecting && !netCli.open && !netCli.resolving){
          std::string k = netCli.failKind.empty() ? netCli.lastKind : netCli.failKind;
          // four different failures, four different causes. They used to share one message, which
          // told him nothing: "nothing answered" can be a wrong address, a closed port, or a firewall.
          // A loopback address can only ever mean this device. Saying so in words beats letting it
          // come out as "nothing answered", which sends everyone looking at firewalls for nothing.
          const std::string& ja = g.joinAddr;
          bool loopback = ja.find("127.0.0.1") != std::string::npos || ja.find("localhost") != std::string::npos
                          || ja.find("[::1]") != std::string::npos || ja.find("0.0.0.0") != std::string::npos;
          if(loopback) why = "THAT ADDRESS IS THIS DEVICE ITSELF. COPY THE ADDRESS FROM THE OTHER MACHINE'S HOST SCREEN.";
          else if(k == "resolve") why = "THE ADDRESS DID NOT RESOLVE. CHECK IT AND TRY AGAIN.";
          else if(k == "connect") why = "NOTHING ANSWERED AT THAT ADDRESS. THE HOST'S FIREWALL MAY BE BLOCKING THE PORT, OR THE ADDRESS IS WRONG.";
          else if(k == "noreply") why = "SOMETHING IS LISTENING THERE BUT IT IS NOT THE GAME. CHECK THE ADDRESS AND THE PORT.";
          else if(k == "refused") why = "THE OTHER SIDE ANSWERED AND REFUSED THE GAME. ASK YOUR FRIEND TO START HOSTING AGAIN.";
          else why = "THE CONNECTION CLOSED BEFORE THE GAME ANSWERED. TRY AGAIN.";
          mazeGameLog("join: failed kind=%s loopback=%d reason=%s", k.c_str(), (int)loopback, netCli.failReason.c_str());
        } else if(netNow() - g.joinT0 > 25.0){
          const std::string& jb = g.joinAddr;
          bool lb2 = jb.find("127.0.0.1") != std::string::npos || jb.find("localhost") != std::string::npos
                     || jb.find("[::1]") != std::string::npos || jb.find("0.0.0.0") != std::string::npos;
          if(lb2) why = "THAT ADDRESS IS THIS DEVICE ITSELF. COPY THE ADDRESS FROM THE OTHER MACHINE'S HOST SCREEN.";
          else why = "NO ANSWER IN 25 SECONDS. IF THE HOST IS A PC, ITS FIREWALL MAY BE BLOCKING THE PORT.";
          mazeGameLog("join: target loopback=%d", (int)lb2);
          mazeGameLog("join: gave up after 25s, connecting=%d resolving=%d open=%d kind=%s reason=%s",
                      (int)netCli.connecting, (int)netCli.resolving, (int)netCli.open,
                      netCli.lastKind.c_str(), netCli.failReason.c_str());
        }
        if(!why.empty()){
          g.joining = false;
          g.onlineMsg = why;
          netCli.close();
          fprintf(stderr, "join: %s\n", why.c_str());
        }
      }
    }
    g.fps = (g.fps > 0.0f) ? (g.fps * 0.90f + (float)(1.0 / std::max(p->dt, 1e-4)) * 0.10f) : (float)(1.0 / std::max(p->dt, 1e-4));
    { static bool nameApplied = false; if(!nameApplied){ nameApplied = true; if(!g_nameOverride.empty()) g.netPlayerName = g_nameOverride; } }
    if(g_onlineScreen){
      static bool placed = false;
      if(!placed){
        placed = true;
        if(!strcmp(g_onlineScreen, "menu")) g.state = 20;
        else if(!strcmp(g_onlineScreen, "host")){
          g.state = 21; g.onlineMsg.clear();
          if(g_serveNow){ char hip[64]; char hb[96];
                          int hp = netHostPort > 0 ? netHostPort : 47101;
                          if(netLocalIp(hip, sizeof hip)) snprintf(hb, sizeof hb, "ws://%s:%d", hip, hp);
                          else snprintf(hb, sizeof hb, "ws://127.0.0.1:%d", hp);
                          g.hostAddr = hb; g.hostOpen(); g.tunnelState = 2;
                          g.onlineMsg = "LOCAL CAPTURE: SERVING WITHOUT A TUNNEL."; }
          else g.tunnelStart();
        }
        else if(!strcmp(g_onlineScreen, "join")){ g.state = 22; g.onlineMsg = "TYPE OR PASTE THE ADDRESS YOUR FRIEND SENT YOU."; }
      }
    }
    if(g_hunterShot && g.state == 1){
      // photo hook: hold a hunter in the open floor ahead, facing the camera, so a build can be
      // judged on whether the rigged model actually draws
      float fx = -std::sin(g.yaw), fz = -std::cos(g.yaw);
      int hi = -1;
      for(int q = 0; q < (int)g.monsters.size(); q++) if(g.monsters[q].kind == 0){ hi = q; break; }
      if(hi < 0) for(int q = 0; q < (int)g.monsters.size(); q++) hi = q;
      if(hi >= 0){
        float d = 2.0f;
        for(float t = 2.6f; t < 3.6f; t += 0.2f){
          float px = g.pos.x + fx * t, pz = g.pos.z + fz * t;
          if(!g.maze.isWall((int)(px / CELL), (int)(pz / CELL))) d = t;
        }
        g.monsters[hi].x = g.pos.x + fx * d; g.monsters[hi].z = g.pos.z + fz * d;
        g.monsters[hi].yaw = g.yaw + 3.14159265f; g.monsters[hi].state = 3; g.monsters[hi].pauseT = 1.0f;
      }
      static int dbg = 0;
      if((dbg++ % 30) == 0)
        fprintf(stderr, "hunter-shot: monsters=%d p=(%.2f,%.2f) yaw=%.2f hunter=(%.2f,%.2f) skel.ok=%d verts=%d cellvis=%d\n",
                (int)g.monsters.size(), g.pos.x, g.pos.z, g.yaw,
                hi<0?0.f:g.monsters[hi].x, hi<0?0.f:g.monsters[hi].z,
                (int)g.skelHunter.ok, g.skelHunter.vertCount,
                hi<0?0:(int)g.visible[g.maze.idx((int)(g.monsters[hi].x / CELL), (int)(g.monsters[hi].z / CELL))]);
    }
    g.render();
    if(g_onlineAuto && !shot.empty() && g.state == 1 && g.netWelcomed > 0 && !g.remotes.empty()){
      float dx = g.remotes[0].x - g.pos.x, dz = g.remotes[0].z - g.pos.z;
      static int oh = 0;
      if(dx * dx + dz * dz > 2.25f && ++oh >= 160){
        if(g_friendDist > 0.0f){   // photo hook: put him a measured distance down an open corridor
          static const float ox[4] = { 1.0f, -1.0f, 0.0f, 0.0f }, oz[4] = { 0.0f, 0.0f, 1.0f, -1.0f };
          int best = -1; float bestLen = 0.0f;
          for(int k = 0; k < 4; k++){
            float len = 0.0f;
            while(len < g_friendDist + 1.0f &&
                  !g.maze.isWall((int)((g.pos.x + ox[k] * (len + 0.5f)) / CELL), (int)((g.pos.z + oz[k] * (len + 0.5f)) / CELL)))
              len += 0.25f;
            if(len > bestLen){ bestLen = len; best = k; }
          }
          if(best >= 0){
            float d = std::min(g_friendDist, bestLen - 0.4f);
            {   // what else is standing in this corridor, so a bright patch can be named
              float ex = g.pos.x + ox[best] * d, ez = g.pos.z + oz[best] * d;
              for(size_t ki = 0; ki < g.keys.size(); ki++){
                float kdx = g.keys[ki].x - ex, kdz = g.keys[ki].z - ez;
                if(kdx*kdx + kdz*kdz < 9.0f) fprintf(stderr, "near-friend: key %d at %.2f,%.2f (%.2f m away)\n", (int)ki, g.keys[ki].x, g.keys[ki].z, std::sqrt(kdx*kdx+kdz*kdz));
              }
              for(size_t ri = 0; ri < g.roomItems.size(); ri++){
                auto& it = g.roomItems[ri];
                float rdx = it.x - ex, rdz = it.z - ez;
                if(rdx*rdx + rdz*rdz < 9.0f) fprintf(stderr, "near-friend: room item %d kind %d at %.2f,%.2f (%.2f m)\n", (int)ri, it.kind, it.x, it.z, std::sqrt(rdx*rdx+rdz*rdz));
              }
            }
            g.remotes[0].x = g.pos.x + ox[best] * d;
            g.remotes[0].z = g.pos.z + oz[best] * d;
            g.remotes[0].yaw = g.yaw + 3.14159265f;
            g.remotes[0].flags &= ~1u;
          }
        }
        {   // photo framing only: turn the camera to where the friend actually is
          float fdx = g.remotes[0].x - g.pos.x, fdz = g.remotes[0].z - g.pos.z;
          if(fdx * fdx + fdz * fdz > 0.04f) g.yaw = std::atan2(-fdx, -fdz);
        }
        for(int k = 0; k < 40; k++){ p->beginFrame(); g.render(); }
        p->screenshot(shot.c_str());
        fprintf(stderr, "online-auto: dist now %.2f m", std::sqrt((g.remotes[0].x-g.pos.x)*(g.remotes[0].x-g.pos.x)+(g.remotes[0].z-g.pos.z)*(g.remotes[0].z-g.pos.z)));
        fprintf(stderr, ", friend %.2f m ahead, welcomed=%d snaps=%d/%d remotes=%d\n",
                std::sqrt(dx * dx + dz * dz), g.netWelcomed, g.netSnapsSent, g.netSnapsRecv, (int)g.remotes.size());
        break;
      }
    }
    if(g_joinWait && !shot.empty() && g.state == 22 && !g.joining && (g.onlineMsg.find("DID NOT") != std::string::npos || g.onlineMsg.find("NOT THERE") != std::string::npos)){
      static int jh = 0;
      if(++jh >= 20){
        for(int k = 0; k < 40; k++){ p->beginFrame(); g.render(); }
        p->screenshot(shot.c_str());
        fprintf(stderr, "join-wait: captured the join screen saying: %s\n", g.onlineMsg.c_str());
        break;
      }
    }
    if(g_tunnelWait && !shot.empty() && g.tunnelState == 2){
      static int th = 0;
      if(++th >= 30){
        for(int k = 0; k < 40; k++){ p->beginFrame(); g.render(); }
        p->screenshot(shot.c_str());
        fprintf(stderr, "tunnel-wait: host screen captured, address %s\n", g.hostAddr.c_str());
        break;
      }
    }
    frame++;
    if(p->headless()){
      if(!shot.empty() && frame == frames) p->screenshot(shot.c_str());
      if(frame >= frames) break;
    }
    p->endFrame();
  }
  if(g.netIsHost || g.netIsClient){
    fprintf(stderr, "net: session ended role=%s welcomed=%d snapsSent=%d snapsRecv=%d remotes=%d world=%016llx\n",
            g.netIsHost ? "host" : "client", g.netWelcomed, g.netSnapsSent, g.netSnapsRecv, (int)g.remotes.size(), g.netBuildHash);
  }
  if(g_tunnelTest){
    // test hook: run a command the way the tunnel will be run and print every captured line
    ChildProc* pr = p->spawnCapture("/bin/sh", (std::string("-c '") + g_tunnelTest + "'").c_str());
    if(!pr){ fprintf(stderr, "tunnel-test: spawn failed\n"); return 1; }
    fprintf(stderr, "tunnel-test: spawned\n");
    int lines = 0;
    for(int i = 0; i < 400 && lines < 12; i++){
      char line[512];
      int r = pr->readLine(line, sizeof line);
      if(r == 1){ fprintf(stderr, "tunnel-test: [%s]\n", line); lines++; }
      else if(r < 0) break;
      struct timespec ts{0, 20 * 1000 * 1000};
      nanosleep(&ts, nullptr);
    }
    pr->kill();
    delete pr;
    fprintf(stderr, "tunnel-test: done, %d lines, killed\n", lines);
    return 0;
  }
  g.tunnelStop();
  g.saveCfg();
  return 0;
}
