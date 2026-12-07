// THE MAZE - native rebuild. Stage A: maze, world, torch lighting, night sky, movement,
// chunked frustum + grid occlusion culling, minimal menu and HUD.
#include "platform.h"
#include "math3d.h"
#include "ui.h"
#include "audio.h"
#include "objmodel.h"
#include "skelmodel.h"
#include "settings.h"
#include "stb_image.h"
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
static const float WALL_H = 3.4f;
static const int MW = 81, MH = 81;
static const float PLAYER_R = 0.42f;
// key codes match GLFW's (letters are ASCII); the game never includes GLFW itself
enum { KEY_A=65, KEY_D=68, KEY_F=70, KEY_S=83, KEY_W=87, KEY_Q=81, KEY_E=69,
       KEY_M=77, KEY_TAB=258, KEY_SPACE=32, KEY_ESC=256, KEY_ENTER=257, KEY_RIGHT=262, KEY_LEFT=263, KEY_DOWN=264, KEY_UP=265, KEY_LSHIFT=340,
       KEY_F1=290, KEY_F11=300, KEY_LALT=342 };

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
  int idx(int x, int z) const { return z * W + x; }
  bool isWall(int x, int z) const { return x < 0 || z < 0 || x >= W || z >= H || grid[idx(x, z)] == 1; }
};


// shape of a generated maze: dead ends, junctions, how much of it loops, and how long the straights are
struct MazeStats { int deadEnds = 0, junctions = 0, cycles = 0, cells = 0, plazas = 0, maxRun = 0; float avgRun = 0; };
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

static float BRAID_P = 0.12f, STUB_P = 0.45f, SIDE_P = 0.0f;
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
  m.monsterCells.clear();
  for(int i = 0; i < (int)floors.size() && (int)m.monsterCells.size() < 2; i++){
    int c = floors[floors.size() - 1 - i];
    if(dist[c] > 20) m.monsterCells.push_back(c);
  }
}

// ---------------------------------------------------------------- textures
static GLuint texFromPixels(int w, int h, const unsigned char* px);
static std::string g_assetRoot = "";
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
  "uniform float uTorchOn, uTorchRange, uFogNear, uFogFar, uAmbient, uTint;\n"
  "uniform vec3 uTintCol;\n"
  "uniform float uBright;\n"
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
  "  vec3 col=base*(vec3(uAmbient*0.55)+vec3(0.55,0.66,0.85)*moon+vec3(1.0,0.93,0.80)*spot);\n"
  "  float f=clamp((length(vWorld-uCam)-uFogNear)/(uFogFar-uFogNear),0.0,1.0);\n"
  "  col=col*1.18*uBright; col=col/(col+0.62);\n"
  "  FragColor=vec4(mix(col,uFogColor,f),1.0);\n"
  "}\n";
static const char* PROP_VS =
  "#version 330 core\n"
  "layout(location=0) in vec3 aPos;\nlayout(location=1) in vec3 aNrm;\nlayout(location=2) in vec2 aUV;\n"
  "layout(location=3) in vec3 aCol;\n"
  "uniform mat4 uVP; uniform mat4 uModel; uniform float uVC;\n"
  "out vec3 vWorld; out vec3 vNrm; out vec2 vUV; out vec3 vCol;\n"
  "void main(){ vec4 w=uModel*vec4(aPos,1.0); vWorld=w.xyz; vNrm=mat3(uModel)*aNrm; vUV=aUV; vCol=mix(vec3(1.0),aCol,uVC); gl_Position=uVP*w; }\n";
static const char* SKY_VS =
  "#version 330 core\n"
  "out vec2 vUV;\n"
  "void main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); vUV=p; gl_Position=vec4(p*2.0-1.0,0.999,1.0); }\n";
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
};
// speeds, sight, hearing and hunter patience match the web build's DIFF table
static const Diff DIFFS[6] = {
  { "PRACTICE",  8, 0, 1.7f, 2.9f,  0.0f, 0.55f, 2.5f,  8.0f, 2.0f, 5.0f, 14, 22, 18.0f },
  { "EASY",      8, 1, 1.7f, 2.9f,  9.0f, 0.70f, 2.5f,  9.0f, 2.0f, 5.0f, 14, 18, 18.0f },
  { "NORMAL",   12, 1, 2.1f, 3.7f, 12.0f, 1.00f, 3.5f, 14.0f, 3.0f, 6.0f, 12, 16, 26.0f },
  { "HARD",     18, 1, 2.5f, 4.6f, 15.0f, 1.45f, 5.0f, 22.0f, 3.0f, 7.0f, 10, 14, 34.0f },
  { "NIGHTMARE",18, 2, 2.5f, 4.6f, 15.0f, 1.45f, 5.0f, 22.0f, 3.0f, 7.0f,  9, 12, 34.0f },
  { "HELL",     24, 2, 3.0f, 6.4f, 18.0f, 1.75f, 7.0f, 30.0f, 4.0f, 8.0f,  8, 10, 44.0f },
};

// noise radii, straight from the web build's NOISE table
static const float NOISE_WALK = 4.5f, NOISE_RUN = 10.0f, NOISE_CROUCH = 1.6f,
                   NOISE_JUMP = 6.0f, NOISE_LAND = 7.5f, NOISE_DROP = 9.0f;

struct Key { float x, z; bool taken = false; };
struct Vent { float x, z; };
struct Monster {
  float x = 0, z = 0;
  float speed = 2.0f;
  int state = 0;           // 0 patrol, 1 chase, 2 search
  std::vector<int> path;
  int pathI = 0;
  float repathT = 0, searchT = 0;
  float lastSeenX = 0, lastSeenZ = 0;
  float yaw = 0, animT = 0;
  float pauseT = 0, unseenT = 0;
  int goalX = -1, goalZ = -1;   // the cell the current path leads to
};

struct Can { float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, spin = 0; bool landed = false; float t = 0; };
struct Battery { float x = 0, z = 0; bool taken = false; };
struct Note { float x = 0, z = 0; std::string text; bool code = false; };
struct Encounter {
  bool active = false, done = false, listening = false, holding = false;
  float t = 0, total = 0, breath = 100, susp = 0, phaseT = 2.0f;
  float closetX = 0, closetZ = 0;
};

struct Game {
  Platform* p = nullptr;
  UiBatch ui;
  GLuint worldProg = 0, skyProg = 0, skyVao = 0, propProg = 0, cubeVao = 0;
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
  std::vector<Can> cans;
  std::vector<Battery> batteries;
  std::vector<Note> notes;
  std::string exitCode = "0000", keypadBuf;
  bool noteOpen = false, mapOpen = false, keypadOpen = false, codeKnown = false;
  int noteIdx = -1;
  float nearNoteD = 1e9f; int nearNote = -1; bool nearDoor = false;
  struct Toast { std::string text; float t = 0.0f; };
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
  int visCellX = -1, visCellZ = -1;
  int drawnChunks = 0, totalChunks = 0;

  // gameplay
  int diffIdx = 2;                 // NORMAL
  int keysNeeded = 12, keysTaken = 0;
  std::vector<Key> keys;
  std::vector<Monster> monsters;
  float doorX = 0, doorZ = 0;
  bool doorOpen = false;
  int menuSel = 0;                 // 0 PLAY, 1 SETTINGS, 2 CONTROLS, 3 QUIT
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
  ObjMesh monMesh[3];
  SkelModel skelHunter, skelBat, skelSlime;   // CC0 rigged monsters, skinned on the CPU
  GLuint hunterTex = 0, whiteTex = 0;
  ObjMesh mKey, mDoor, mBattery, mCan, mGrate, mKeypad, mNote;   // CC0 prop models
  float propT = 0.0f;      // clock for the prop animation
  float doorAnim = 0.0f;   // 0 shut, 1 fully swung open
  float doorYaw = 0.0f;    // turns the whole door assembly to face the corridor
  float grateAnim = 0.0f;  // the vent grille over the player's head, 0 shut 1 lifted
  Settings st;
  std::string cfgPath;
  float fps = 0.0f, bobT = 0.0f, bobOff = 0.0f;
  int setTab = 0, setRow = 0, rebindAction = -1, settingsReturn = 0;
  float mouseX = 0, mouseY = 0;    // framebuffer pixels, for the mouse-driven menus
  bool clickNow = false;
  int uiClickRow = -1;             // a settings row the mouse clicked, consumed by settingsInput
  GLuint sceneFbo = 0, sceneCol = 0, sceneDepth = 0;
  int sceneW = 0, sceneH = 0;
  float stepT = 0.0f;
  bool usedAssets = false;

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
  toasts.push_back(Toast{ text, 0.0f });
  if(toasts.size() > 4) toasts.erase(toasts.begin());
}

void Game::updateAtmosphere(float dt){
  // noise meter: shows how loud you were a moment ago
  noiseLevel = std::max(0.0f, noiseLevel - dt * 0.9f);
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
  for(auto& t : toasts) t.t += dt;
  // ambient events: something creaks or drips somewhere in the maze
  ambT -= dt;
  if(ambT <= 0.0f){
    ambT = 6.0f + ((float)(rand() % 1000) / 1000.0f) * 11.0f;
    if(rand() % 100 < 55) audio.creak(); else audio.drip();
  }
  // your own breathing, harder when you are winded or hiding
  breathT -= dt;
  if(breathT <= 0.0f){
    float winded = 1.0f - stamina;
    bool want = winded > 0.45f || enc.active || (danger > 0.5f);
    if(want){ audio.breath(1.0f); breathT = 1.9f + (1.0f - winded) * 1.2f; }
    else breathT = 1.2f;
  }
  // the hunter breathing on the other side of the vent
  if(enc.active){
    monBreathT -= dt;
    if(monBreathT <= 0.0f){ audio.breath(0.62f); monBreathT = 2.4f; }
  } else monBreathT = 0.0f;
  // dust motes: they drift down and are recycled around you
  for(auto& m : motes){
    m.ph += dt * 0.6f;
    m.y -= m.vy * dt;
    m.x += std::sin(m.ph) * 0.05f * dt;
    if(m.y < 0.25f) m.y = 2.7f;
    float ddx = m.x - pos.x, ddz = m.z - pos.z;
    if(ddx * ddx + ddz * ddz > 81.0f){
      m.x = pos.x + ((float)(rand() % 1000) / 1000.0f - 0.5f) * 10.0f;
      m.z = pos.z + ((float)(rand() % 1000) / 1000.0f - 0.5f) * 10.0f;
      m.y = 0.4f + ((float)(rand() % 1000) / 1000.0f) * 2.2f;
    }
  }
  while(!toasts.empty() && toasts.front().t > 3.2f) toasts.erase(toasts.begin());
}

void Game::emitNoise(float x, float z, float radius){
  noiseLevel = std::max(noiseLevel, clampf(radius / 10.0f, 0.0f, 1.0f));
  const Diff& d = DIFFS[diffSel];
  for(auto& mn : monsters){
    if(mn.state == 1) continue;                 // already chasing, no need to investigate
    float dx = x - mn.x, dz = z - mn.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    float effective = radius * d.hear;
    if(dist > effective) continue;
    // a close noise is pinpointed, a distant one is only a guess
    float err = dist < 4.0f ? 0.3f : clampf(dist * 0.10f, 0.0f, 3.0f);
    float rx = ((float)(rand() % 1000) / 1000.0f * 2.0f - 1.0f) * err;
    float rz = ((float)(rand() % 1000) / 1000.0f * 2.0f - 1.0f) * err;
    int tx = (int)((x + rx) / CELL), tz = (int)((z + rz) / CELL);
    if(maze.isWall(tx, tz)){ tx = (int)(mn.x / CELL); tz = (int)(mn.z / CELL); }
    mn.lastSeenX = (tx + 0.5f) * CELL;
    mn.lastSeenZ = (tz + 0.5f) * CELL;
    mn.state = 2;
    mn.searchT = d.searchTime;
    mn.repathT = 0.0f;
    mn.pauseT = 0.0f;
  }
}

void Game::updateVisibility(){
  int cx = (int)(pos.x / CELL), cz = (int)(pos.z / CELL);
  if(cx == visCellX && cz == visCellZ && !visible.empty()) return;
  visCellX = cx; visCellZ = cz;
  visible.assign((size_t)maze.W * maze.H, 0);
  const int R = 9;   // fog distance in cells
  for(int dz = -R; dz <= R; dz++)
    for(int dx = -R; dx <= R; dx++){
      if(dx * dx + dz * dz > R * R) continue;
      int x = cx + dx, z = cz + dz;
      if(x < 0 || z < 0 || x >= maze.W || z >= maze.H) continue;
      if(losClear(maze, cx, cz, x, z)) visible[maze.idx(x, z)] = 1;
    }
  visible[maze.idx(cx, cz)] = 1;
}

void Game::updatePlayer(float dt){
  // speeds match the web build: crouch 1.7, walk 3.3, run 5.6
  const float speed = 3.3f, sprint = 5.6f, crouchSpeed = 1.7f;
  bool dFwd = st.down(p->in.down, p->in.mouse, A_FWD), dBack = st.down(p->in.down, p->in.mouse, A_BACK);
  bool dLeft = st.down(p->in.down, p->in.mouse, A_LEFT), dRight = st.down(p->in.down, p->in.mouse, A_RIGHT);
  float fw = (dFwd ? 1.0f : 0.0f) - (dBack ? 1.0f : 0.0f);
  float strafe = (dRight ? 1.0f : 0.0f) - (dLeft ? 1.0f : 0.0f);
  // lean: peek keys slide and roll the camera a little
  float leanIn = (st.down(p->in.down, p->in.mouse, A_PEEK_R) ? 1.0f : 0.0f)
               - (st.down(p->in.down, p->in.mouse, A_PEEK_L) ? 1.0f : 0.0f);
  lean += (leanIn - lean) * clampf(dt * 9.0f, 0.0f, 1.0f);
  if(hidden){ fw = 0.0f; strafe = 0.0f; }
  bool wantCrouch = st.down(p->in.down, p->in.mouse, A_CROUCH);
  if(hidden) wantCrouch = true;
  crouching = wantCrouch;
  bool wantSprint = st.down(p->in.down, p->in.mouse, A_RUN) && !wantCrouch && stamina > 0.02f && fw > 0.0f;
  float sp = wantCrouch ? crouchSpeed : (wantSprint ? sprint : speed);
  if(!grounded) sp *= 0.7f;
  stamina = clampf(stamina + (wantSprint ? -0.22f : 0.14f) * dt, 0.0f, 1.0f);
  float sy = std::sin(yaw), cy = std::cos(yaw);
  float vx = (-sy * fw + cy * strafe) * sp * dt;
  float vz = (-cy * fw - sy * strafe) * sp * dt;
  // axis-separated collision against the grid
  if(!solidAt(pos.x + vx + (vx > 0 ? PLAYER_R : -PLAYER_R), pos.z)) pos.x += vx;
  if(!solidAt(pos.x, pos.z + vz + (vz > 0 ? PLAYER_R : -PLAYER_R))) pos.z += vz;
  // jump and gravity; landing is loud
  float targetEye = crouching ? 1.05f : 1.62f;
  if(!grounded){
    vy -= 12.0f * dt;
    eyeY += vy * dt;
    if(eyeY <= targetEye){
      eyeY = targetEye; vy = 0.0f; grounded = true;
      emitNoise(pos.x, pos.z, NOISE_LAND);
    }
  } else {
    eyeY += (targetEye - eyeY) * clampf(dt * 10.0f, 0.0f, 1.0f);
  }
  if(st.pressed(p->in.pressed, p->in.mousePressed, A_JUMP) && grounded && !hidden){
    vy = 4.6f; grounded = false;
    emitNoise(pos.x, pos.z, NOISE_JUMP);
  }
  pos.y = eyeY;
  // throw a can: it clatters where it lands and pulls the hunter there
  canCooldown = std::max(0.0f, canCooldown - dt);
  if(st.pressed(p->in.pressed, p->in.mousePressed, A_THROW) && canCooldown <= 0.0f && !hidden){
    canCooldown = 1.4f;
    float cp = std::cos(pitch);
    float fx = -std::sin(yaw) * cp, fy = std::sin(pitch), fz = -std::cos(yaw) * cp;
    Can c;
    c.x = pos.x + fx * 0.4f; c.z = pos.z + fz * 0.4f; c.y = eyeY - 0.15f;
    c.vx = fx * 8.5f; c.vy = 2.4f + fy * 3.0f; c.vz = fz * 8.5f;
    cans.push_back(c);
  }
  for(auto& c : cans){
    if(c.landed){ c.t += dt; continue; }
    c.vy -= 14.0f * dt;
    float nx = c.x + c.vx * dt, nz = c.z + c.vz * dt;
    if(!solidAt(nx, nz)){ c.x = nx; c.z = nz; }
    else { c.vx *= -0.35f; c.vz *= -0.35f; }
    c.y += c.vy * dt;
    c.spin += dt * 9.0f;
    if(c.y <= 0.07f){
      c.landed = true; c.y = 0.07f; c.t = 0.0f;
      emitNoise(c.x, c.z, NOISE_DROP);
    }
  }
  cans.erase(std::remove_if(cans.begin(), cans.end(), [](const Can& c){ return c.landed && c.t > 5.0f; }), cans.end());

  float msens = 0.0026f * (st.sens / 100.0f);
  yaw -= (float)p->in.dx * msens;
  pitch = clampf(pitch - (float)p->in.dy * msens * (st.invertY ? -1.0f : 1.0f), -1.35f, 1.35f);
  if(st.pressed(p->in.pressed, p->in.mousePressed, A_FLASH)) torchOn = !torchOn;
  if(p->in.pressed[KEY_M]) audio.toggleMute();
  float moved = std::sqrt(vx * vx + vz * vz) / std::max(dt, 1e-4f);
  if(st.bob && moved > 0.5f && !hidden){ bobT += dt * (wantSprint ? 11.0f : 8.0f); bobOff = std::sin(bobT) * 0.035f; }
  else { bobOff *= 0.90f; }
  if(moved > 0.5f && !hidden){
    stepT -= dt;
    if(stepT <= 0.0f){
      stepT = wantSprint ? 0.31f : (crouching ? 0.62f : 0.46f);
      audio.footstep(crouching ? 2 : (wantSprint ? 1 : 0));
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
  if(hidden && !nearVent) hidden = false;
  bool interactNow = st.pressed(p->in.pressed, p->in.mousePressed, A_INTERACT);
  if(interactNow && !enc.active && !hidden && nearNote >= 0 && aimedAt(notes[nearNote].x, notes[nearNote].z, 0.966f)){
    noteIdx = nearNote; noteOpen = true;
    if(notes[noteIdx].code) codeKnown = true;
  } else if(interactNow && !enc.active && !hidden && nearDoor && keysTaken >= keysNeeded && !doorOpen && aimedAt(doorX, doorZ, 0.966f)){
    keypadOpen = true; keypadBuf.clear();
  } else if(interactNow && nearVent && !enc.active){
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
    eyeY += (1.18f - eyeY) * clampf(dt * 10.0f, 0.0f, 1.0f);
    pos.y = eyeY;
    crouching = true;
  }
  battery = clampf(battery + (torchOn ? -0.006f : 0.002f) * dt, 0.0f, 1.0f);
  if(battery <= 0.0f && torchOn){ torchOn = false; toast("THE TORCH IS DEAD"); }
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
  enc.holding = st.down(p->in.down, p->in.mouse, A_JUMP);   // hold breath on the jump key, as the web build does
  enc.phaseT -= dt;
  if(enc.phaseT <= 0.0f){
    if(!enc.listening){
      enc.listening = true;
      enc.phaseT = 2.0f + ((float)(rand() % 1000) / 1000.0f) * 1.4f + enc.t / enc.total * 1.5f;
    } else {
      enc.listening = false;
      float base = 2.0f + ((float)(rand() % 1000) / 1000.0f) * 1.4f - enc.t / enc.total * 1.6f;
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
      int tx = 1 + rand() % (maze.W - 2), tz = 1 + rand() % (maze.H - 2);
      for(int tries = 0; tries < 200 && maze.isWall(tx, tz); tries++){ tx = 1 + rand() % (maze.W - 2); tz = 1 + rand() % (maze.H - 2); }
      bfsPath(maze, (int)(mn.x / CELL), (int)(mn.z / CELL), tx, tz, mn.path);
      mn.pathI = 0;
    }
    toast("IT LOSES INTEREST AND SHUFFLES AWAY");
  }
}

void Game::updateGame(float dt){
  const Diff& d = DIFFS[diffSel];
  propT += dt;
  doorAnim = doorOpen ? std::min(1.0f, doorAnim + dt * 1.1f) : std::max(0.0f, doorAnim - dt * 2.0f);
  grateAnim += ((hidden ? 1.0f : 0.0f) - grateAnim) * std::min(1.0f, dt * 7.0f);
  // key pickup
  for(auto& k : keys){
    if(k.taken) continue;
    float dx = k.x - pos.x, dz = k.z - pos.z;
    if(dx * dx + dz * dz < 1.5f * 1.5f){ k.taken = true; keysTaken++; audio.key(); }
  }
  // all the keys are in: the door still needs the code from the keypad
  // battery pickups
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
      float hdx = mn.x - hideX, hdz = mn.z - hideZ;
      if(hdx * hdx + hdz * hdz < 2.2f * 2.2f){ startEncounter(); break; }
    }
  }
  if(enc.active) updateEncounter(dt);
  updateAtmosphere(dt);

  // monsters: chase when they can see the player, otherwise patrol toward a wandering target
  int pcx = (int)(pos.x / CELL), pcz = (int)(pos.z / CELL);
  for(auto& mn : monsters){
    int mcx = (int)(mn.x / CELL), mcz = (int)(mn.z / CELL);
    float dx = pos.x - mn.x, dz = pos.z - mn.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    bool sees = !hidden && !g_calmShot && dist < d.vision && losClear(maze, mcx, mcz, pcx, pcz);
    if(sees){
      mn.state = 1; mn.unseenT = 0.0f; mn.pauseT = 0.0f;
      mn.lastSeenX = pos.x; mn.lastSeenZ = pos.z;
    } else if(mn.state == 1){
      // keep chasing the last known spot for a while before giving up
      mn.unseenT += dt;
      if(mn.unseenT > d.loseSight){ mn.state = 2; mn.searchT = d.searchTime; mn.repathT = 0.0f; }
    }
    if(mn.state == 2){ mn.searchT -= dt; if(mn.searchT <= 0) mn.state = 0; }

    if(dist < 1.15f && !hidden){ state = 5; endSel = 0; audio.lose(); }
    if(state != 1) return;                      // caught: stop simulating this frame

    mn.animT += dt;
    // a hunter that reached its patrol target stands and listens for a moment
    if(mn.state == 0 && mn.pauseT > 0.0f){ mn.pauseT -= dt; continue; }
    mn.repathT -= dt;
    int gtx = pcx, gtz = pcz;
    if(mn.state == 2){ gtx = (int)(mn.lastSeenX / CELL); gtz = (int)(mn.lastSeenZ / CELL); }
    bool exhausted = (mn.pathI >= (int)mn.path.size());
    if(mn.state == 0){
      // patrol: one destination at a time; on arrival stand and listen, then pick another
      if(exhausted){
        if(!mn.path.empty()){
          mn.pauseT = d.pauseMin + ((float)(rand() % 1000) / 1000.0f) * (d.pauseMax - d.pauseMin);
          mn.path.clear();
          mn.pathI = 0;
          mn.goalX = mn.goalZ = -1;
        }
        if(mn.pauseT > 0.0f) continue;
        int pick = keys.empty() ? -1 : (int)(rand() % (int)keys.size());
        if(pick >= 0){ gtx = (int)(keys[pick].x / CELL); gtz = (int)(keys[pick].z / CELL); }
        else { gtx = maze.exitX; gtz = maze.exitZ; }
        if(bfsPath(maze, mcx, mcz, gtx, gtz, mn.path)){
          mn.pathI = mn.path.size() > 1 ? 1 : 0;   // skip the cell it is standing in
          mn.goalX = gtx; mn.goalZ = gtz;
        }
      }
    } else if(exhausted || mn.repathT <= 0.0f || gtx != mn.goalX || gtz != mn.goalZ){
      mn.repathT = 0.45f;
      if(bfsPath(maze, mcx, mcz, gtx, gtz, mn.path)){
        mn.pathI = mn.path.size() > 1 ? 1 : 0;
        mn.goalX = gtx; mn.goalZ = gtz;
      }
    }
    float sp = (mn.state == 1 ? d.chase : d.patrol) * dt;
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
  glUniform3f(glGetUniformLocation(propProg, "uFogColor"), 0.043f, 0.086f, 0.133f);
  glUniform1f(glGetUniformLocation(propProg, "uTorchOn"), torchOn ? 1.0f : 0.0f);
  glUniform1f(glGetUniformLocation(propProg, "uTorchRange"), 22.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFogNear"), 2.0f);
  glUniform1f(glGetUniformLocation(propProg, "uFogFar"), st.fogFar);
  glUniform1f(glGetUniformLocation(propProg, "uAmbient"), 0.42f);
  glUniform1f(glGetUniformLocation(propProg, "uBright"), st.brightness);
  glUniform1i(glGetUniformLocation(propProg, "uTex"), 0);
  glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  GLint uTintCol = glGetUniformLocation(propProg, "uTintCol");
  glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
  glBindTexture(GL_TEXTURE_2D, wallTex);
  glBindVertexArray(cubeVao);
  GLint uModel = glGetUniformLocation(propProg, "uModel");
  // keys: the CC0 key model, turning slowly and floating just off the floor
  for(auto& k : keys){
    if(k.taken) continue;
    bool vis = visible[maze.idx((int)(k.x / CELL), (int)(k.z / CELL))];
    if(!vis) continue;
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 2.6f);
    glUniform3f(uTintCol, 1.0f, 0.78f, 0.30f);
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
    glBindTexture(GL_TEXTURE_2D, 0);
    for(auto& mn : monsters){
      int mx = (int)(mn.x / CELL), mz = (int)(mn.z / CELL);
      if(mx < 0 || mz < 0 || mx >= maze.W || mz >= maze.H) continue;
      if(!visible[maze.idx(mx, mz)]) continue;
      Mat4 m = modelFor(mn.x, 0.02f, mn.z, 1.25f, 0.005f, 1.25f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.05f);
      glUniform3f(uTintCol, 0.0f, 0.0f, 0.0f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
    }
    glBindTexture(GL_TEXTURE_2D, wallTex);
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
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.6f);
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
      glUniform3f(uTintCol, doorOpen ? 0.60f : 1.0f, doorOpen ? 0.90f : 0.76f, doorOpen ? 0.68f : 0.46f);
      if(mDoor.ok){
        // the vault door sits in a built frame so the round leaf reads as a door and not a disc:
        // two posts and a header fill the cell face, the leaf swings on the left post
        const float leaf = 2.30f;                  // leaf diameter inside the frame opening
        Mat4 base = matT(doorX, 0.0f, doorZ) * matRy(doorYaw);
        auto box = [&](float lx, float ly, float lz, float sx, float sy, float sz){
          Mat4 mm = base * matT(lx, ly, lz) * modelFor(0, 0, 0, sx, sy, sz);
          glUniformMatrix4fv(uModel, 1, GL_FALSE, mm.m);
          glDrawArrays(GL_TRIANGLES, 0, 36);
        };
        box(-1.31f, WALL_H * 0.5f, 0.0f, 0.30f, WALL_H, 0.36f);
        box( 1.31f, WALL_H * 0.5f, 0.0f, 0.30f, WALL_H, 0.36f);
        box( 0.0f, (leaf + WALL_H) * 0.5f, 0.0f, 2.62f, WALL_H - leaf, 0.36f);
        // the leaf: the model is 0.53 thick, 2.0 tall and 2.14 wide in its own units
        float sX = 0.30f / 0.53f, sY = leaf / 2.0f, sZ = leaf / 2.137f;
        Mat4 full = base * matT(-leaf * 0.5f, 0.0f, 0.0f) * matRy(-doorAnim * 1.55f)
                  * matT(leaf * 0.5f, 0.0f, 0.0f) * matRy(1.5707964f);
        full.m[0] *= sX; full.m[1] *= sX; full.m[2] *= sX; full.m[3] *= sX;
        full.m[4] *= sY; full.m[5] *= sY; full.m[6] *= sY; full.m[7] *= sY;
        full.m[8] *= sZ; full.m[9] *= sZ; full.m[10] *= sZ; full.m[11] *= sZ;
        glUniformMatrix4fv(uModel, 1, GL_FALSE, full.m);
        glBindVertexArray(mDoor.vao);
        glDrawArrays(GL_TRIANGLES, 0, mDoor.count);
        glBindVertexArray(cubeVao);
      } else {
        Mat4 m = modelFor(doorX, WALL_H * 0.5f, doorZ, 2.4f, WALL_H, 0.35f);
        glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
        glDrawArrays(GL_TRIANGLES, 0, 36);
      }
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      // the keypad beside the door: lit while the code panel is open in front of you
      if(mKeypad.ok){
        float sc2 = 0.42f / mKeypad.height;
        float glow = keypadOpen ? 2.2f : 0.85f;
        Mat4 km = matT(doorX, 0.0f, doorZ) * matRy(doorYaw) * matT(-1.72f, 1.22f, 0.22f) * matS(sc2);
        glUniformMatrix4fv(uModel, 1, GL_FALSE, km.m);
        glUniform1f(glGetUniformLocation(propProg, "uTint"), glow);
        glUniform3f(uTintCol, 0.62f, 0.86f, 0.70f);
        glBindVertexArray(mKeypad.vao);
        glDrawArrays(GL_TRIANGLES, 0, mKeypad.count);
        glBindVertexArray(cubeVao);
        glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
        glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
      }
      glBindTexture(GL_TEXTURE_2D, wallTex);
    }
  }
  // monsters
  int mi = (diffSel >= 4) ? 1 : (diffSel >= 2 ? 0 : 2);   // bats, skeletons, slimes
  for(auto& mn : monsters){
    bool vis = visible[maze.idx((int)(mn.x / CELL), (int)(mn.z / CELL))];
    if(!vis) continue;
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
      int ai = (mn.state == 1) ? 2 : (mn.pauseT > 0.0f ? 0 : 1);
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
      glDrawElements(GL_TRIANGLES, sk->indexCount, GL_UNSIGNED_INT, (void*)0);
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

void Game::ensureMsTarget(int w, int h){
  if(w == msW && h == msH && msFbo) return;
  msW = w; msH = h;
  if(!msFbo){ glGenFramebuffers(1, &msFbo); glGenRenderbuffers(1, &msCol); glGenRenderbuffers(1, &msDepth); }
  glBindRenderbuffer(GL_RENDERBUFFER, msCol);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER, msDepth);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msCol);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::render(){
  Vec3 fwd(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
  Vec3 right(std::cos(yaw), 0, -std::sin(yaw));
  Vec3 up0 = cross(right, fwd);
  Vec3 eye = pos + right * (lean * (hidden ? 0.34f : 0.62f));
  eye.y += hidden ? 0.0f : bobOff;
  float roll = -lean * (hidden ? 0.09f : 0.10f);
  Vec3 up = up0 * std::cos(roll) + right * std::sin(roll);
  Mat4 view = Mat4::lookAt(eye, eye + fwd, up);
  int rw = (int)((float)p->width * st.scale); if(rw < 320) rw = 320;
  int rh = (int)((float)p->height * st.scale); if(rh < 180) rh = 180;
  ensureSceneTarget(rw, rh);
  Mat4 proj = Mat4::perspective(st.fov, (float)rw / (float)rh, 0.06f, st.fogFar + 8.0f);
  Mat4 vp = proj * view;
  frustum.fromMatrix(vp);

  if(st.aa){ ensureMsTarget(rw, rh); glBindFramebuffer(GL_FRAMEBUFFER, msFbo); }
  else glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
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
  glUniform1f(glGetUniformLocation(skyProg, "uTanHalf"), std::tan(st.fov * 3.14159265f / 360.0f));
  glUniform1f(glGetUniformLocation(skyProg, "uAspect"), (float)rw / (float)rh);
  glBindVertexArray(skyVao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);

  glUseProgram(worldProg);
  glUniformMatrix4fv(glGetUniformLocation(worldProg, "uVP"), 1, GL_FALSE, vp.m);
  glUniform3f(glGetUniformLocation(worldProg, "uCam"), eye.x, eye.y, eye.z);
  Vec3 torchPos = eye;
  glUniform3f(glGetUniformLocation(worldProg, "uTorchPos"), torchPos.x, torchPos.y - 0.12f, torchPos.z);
  glUniform3f(glGetUniformLocation(worldProg, "uTorchDir"), fwd.x, fwd.y, fwd.z);
  glUniform3f(glGetUniformLocation(worldProg, "uMoonDir"), moonDir.x, moonDir.y, moonDir.z);
  glUniform3f(glGetUniformLocation(worldProg, "uFogColor"), 0.043f, 0.086f, 0.133f);
  glUniform1f(glGetUniformLocation(worldProg, "uTorchOn"), (torchOn && state != 0) ? 1.0f : 0.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uTorchRange"), 22.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uFogNear"), 2.0f);
  glUniform1f(glGetUniformLocation(worldProg, "uFogFar"), st.fogFar);
  glUniform1f(glGetUniformLocation(worldProg, "uAmbient"), 0.42f);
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

  // resolve the multisample target first when antialiasing is on
  if(st.aa){
    glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sceneFbo);
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, rw, rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  // upscale the scaled render target to the window, then draw the HUD at full resolution
  glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->targetFbo());
  glBlitFramebuffer(0, 0, rw, rh, 0, 0, p->width, p->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, p->targetFbo());
  glViewport(0, 0, p->width, p->height);

  drawHud();
}

// ---------------------------------------------------------------- menu chrome
bool Game::aimedAt(float x, float z, float maxCos){
  float dx = x - pos.x, dz = z - pos.z;
  float len = std::sqrt(dx * dx + dz * dz);
  if(len < 1e-4f) return true;
  float fx = -std::sin(yaw), fz = -std::cos(yaw);
  return (dx / len) * fx + (dz / len) * fz >= maxCos;
}

void Game::glow(float cx, float cy, float rad, float r, float g, float b, float a){
  for(int k = 0; k < 12; k++) ui.disc(cx, cy, rad * (1.0f - (float)k * 0.075f), r, g, b, a * 0.055f, 40);
}

void Game::screenBg(float W, float H, float dim){
  // what the browser build paints: a dark vertical gradient, two soft glows and faint scanlines
  const int BANDS = 40;
  for(int i = 0; i < BANDS; i++){
    float t = (float)i / (float)(BANDS - 1), r, g, b;
    if(t < 0.45f){ float u = t / 0.45f; r = 0.106f + (0.043f - 0.106f) * u; g = 0.090f + (0.039f - 0.090f) * u; b = 0.125f + (0.055f - 0.125f) * u; }
    else { float u = (t - 0.45f) / 0.55f; r = 0.043f + (0.012f - 0.043f) * u; g = 0.039f + (0.012f - 0.039f) * u; b = 0.055f + (0.016f - 0.055f) * u; }
    ui.quad(0, (float)H * t - 1.0f, (float)W, (float)H / (float)(BANDS - 1) + 2.0f, r, g, b, dim);
  }
  glow((float)W * 0.30f, (float)H * 0.18f, (float)W * 0.55f, 0.70f, 0.12f, 0.10f, 0.55f * dim);
  glow((float)W * 0.76f, (float)H * 0.74f, (float)W * 0.50f, 0.30f, 0.20f, 0.45f, 0.45f * dim);
  for(float y = 0; y < (float)H; y += 3.0f) ui.quad(0, y, (float)W, 1.0f, 1.0f, 1.0f, 1.0f, 0.018f * dim);
}

void Game::titleBlock(float cx, float y, const char* title, const char* sub){
  float tw = ui.trackedWidth(title, 7.2f, 7.0f), tx = cx - tw * 0.5f;
  for(int k = 5; k >= 1; k--) ui.textTracked(tx, y, title, 7.2f, 7.0f, 0.62f, 0.09f, 0.09f, 0.055f * (float)k);
  ui.textTracked(tx, y, title, 7.2f, 7.0f, 0.95f, 0.91f, 0.87f);
  ui.textTracked(tx + 1.4f, y, title, 7.2f, 7.0f, 0.95f, 0.91f, 0.87f, 0.80f);
  ui.textTrackedCentered(cx, y + 96.0f, sub, 1.05f, 3.2f, 0.55f, 0.51f, 0.47f);
  float ry = y + 128.0f;
  for(int i = 0; i < 64; i++){
    float t = (float)i / 63.0f, a = 1.0f - std::fabs(t - 0.5f) * 2.0f;
    ui.quad(cx - 96.0f + (float)i * 3.0f, ry, 3.2f, 1.5f, 0.10f + 0.39f * a, 0.04f + 0.09f * a, 0.04f + 0.09f * a, 1.0f);
  }
  ui.diamond(cx, ry, 0.75f, 0.22f, 0.17f, 1.0f, 4.5f);
}

bool Game::menuButton(float cx, float cy, float w, float h, const char* label, const char* sub, int kind, bool forceHot){
  bool hov = forceHot || hit(cx - w * 0.5f, cy, w, h);
  float x = cx - w * 0.5f, y = cy - (hov ? 1.0f : 0.0f);
  bool click = clickNow && hit(x, y, w, h);
  float tr, tg, tb, br, bg, bb;
  if(kind == 1){ tr = hov ? 0.34f : 0.30f; tg = hov ? 0.12f : 0.09f; tb = hov ? 0.10f : 0.07f; br = 0.11f; bg = 0.047f; bb = 0.047f; }
  else { tr = hov ? 0.18f : 0.15f; tg = hov ? 0.15f : 0.135f; tb = hov ? 0.17f : 0.16f; br = 0.055f; bg = 0.05f; bb = 0.07f; }
  ui.quad(x, y, w, h * 0.55f, tr, tg, tb, 0.97f);
  ui.quad(x, y + h * 0.55f, w, h * 0.45f, br, bg, bb, 0.97f);
  if(hov) for(int k = 3; k >= 1; k--) ui.frame(x - (float)k, y - (float)k, w + 2.0f * (float)k, h + 2.0f * (float)k, 1.0f, 0.68f, 0.16f, 0.14f, 0.055f * (float)k);
  ui.frame(x, y, w, h, 1.5f, hov ? 0.56f : 0.23f, hov ? 0.16f : 0.20f, hov ? 0.14f : 0.24f, 1.0f);
  if(sub && *sub){
    ui.textTrackedCentered(cx, y + h * 0.5f - 17.0f, label, 1.6f, 3.0f, hov ? 1.0f : 0.81f, hov ? 1.0f : 0.78f, hov ? 1.0f : 0.74f);
    ui.textTrackedCentered(cx, y + h * 0.5f + 6.0f, sub, 0.95f, 1.8f, 0.49f, 0.45f, 0.42f);
  } else {
    ui.textTrackedCentered(cx, y + h * 0.5f - 6.0f, label, 1.6f, 3.0f, hov ? 1.0f : 0.81f, hov ? 1.0f : 0.78f, hov ? 1.0f : 0.74f);
  }
  return click;
}

void Game::applySlider(int tab, int row, float t){
  t = clampf(t, 0.0f, 1.0f);
  if(tab == 0){
    if(row == 1) st.scale = 0.40f + t * 0.60f;
    else if(row == 2) st.uiScale = 0.75f + t * 0.75f;
    else if(row == 3) st.fogFar = 16.0f + t * 44.0f;
    else if(row == 4) st.fov = 60.0f + t * 40.0f;
    else if(row == 5) st.brightness = 0.50f + t * 1.30f;
  } else if(tab == 1){
    int v = (int)(t * 100.0f + 0.5f);
    if(row == 0) st.volume = v; else if(row == 1) st.sfxVol = v; else if(row == 2) st.monVol = v;
    audio.setVolumes(st.volume, st.sfxVol, st.monVol);
  } else if(tab == 2 && row == A_COUNT){
    st.sens = 20.0f + t * 180.0f;
  }
  saveCfg();
}

void Game::drawHud(){
  // the GUI is laid out on a virtual canvas and scaled at upload, so one setting resizes the HUD,
  // the menus and the text together. The 3D scene always renders at the real window size.
  int RW = p->width, RH = p->height;
  float W = (float)RW / st.uiScale, H = (float)RH / st.uiScale;
  ui.setScale(st.uiScale);
  char buf[160];
  mouseX = (float)p->in.mx / st.uiScale; mouseY = (float)p->in.my / st.uiScale; clickNow = p->in.mousePressed[0];
  if(state == 0){
    screenBg(W, H, 1.0f);
    titleBlock(W * 0.5f, H * 0.085f, "THE MAZE", "FIND THE KEYS - OPEN THE DOOR - DO NOT BE CAUGHT");
    const char* items[3] = { "PLAY", "SETTINGS", "QUIT" };
    const char* subs[3] = { "PICK A MODE", "", "" };
    float bw = 300, bh = 54, by = H * 0.40f;
    for(int i = 0; i < 3; i++){
      float cy = by + (float)i * (bh + 12.0f);
      bool hov = hit(W * 0.5f - bw * 0.5f, cy, bw, bh);
      if(hov) menuSel = i;
      int kind = (i == 0) ? 1 : (i == 2 ? 2 : 0);
      if(menuButton(W * 0.5f, cy, bw, bh, items[i], subs[i], kind, menuSel == i && !hov)){
        if(i == 0){ modeSel = 0; state = 9; }
        else if(i == 1){ setTab = 0; setRow = 0; rebindAction = -1; settingsReturn = 0; state = 6; }
        else p->requestClose();
      }
    }
    // best time per difficulty, as the web build shows on the menu. At a big GUI scale on a small
    // window there is no room beside the buttons, so it steps out rather than overlapping them.
    if(W >= 960.0f){
      float bx = W - 300.0f, by2 = H * 0.40f;
      ui.quad(bx - 18, by2 - 36, 272, 40 + 6 * 26, 0.05f, 0.05f, 0.06f, 0.72f);
      ui.frame(bx - 18, by2 - 36, 272, 40 + 6 * 26, 1, 0.24f, 0.20f, 0.22f, 0.9f);
      ui.textTracked(bx, by2 - 24, "BEST TIMES", 1.2f, 1.8f, 0.72f, 0.66f, 0.62f);
      for(int i = 0; i < 6; i++){
        float y = by2 + i * 26.0f;
        ui.textTracked(bx, y, DIFFS[i].label, 1.1f, 1.2f, 0.58f, 0.55f, 0.53f);
        char tb[32];
        if(st.bestSet[i]) snprintf(tb, sizeof tb, "%02d:%02d", (int)st.best[i] / 60, (int)st.best[i] % 60);
        else snprintf(tb, sizeof tb, "--:--");
        ui.text(bx + 172, y, tb, 1.2f, st.bestSet[i] ? 0.92f : 0.36f, st.bestSet[i] ? 0.72f : 0.36f, st.bestSet[i] ? 0.36f : 0.40f);
      }
    }
    ui.textTracked(W - 268, H - 26, "THE MAZE  v3.10.0", 1.0f, 1.6f, 0.32f, 0.30f, 0.30f);
  } else if(state == 9){
    screenBg(W, H, 1.0f);
    ui.textTrackedCentered(W * 0.5f, 44, "SELECT MODE", 2.2f, 6.0f, 0.88f, 0.85f, 0.81f);
    float cw = 360, ch = 236, gap = 28;
    float x0 = (W - (2 * cw + gap)) * 0.5f, cy = (H - ch) * 0.5f - 26.0f;
    for(int i = 0; i < 2; i++){
      float x = x0 + i * (cw + gap);
      bool hov = hit(x, cy, cw, ch);
      if(hov) modeSel = i;
      if(hov && clickNow && i == 0) buildPreview();
      bool sel = (modeSel == i), locked = (i == 1);
      ui.quad(x, cy, cw, ch, sel ? 0.15f : 0.06f, sel ? 0.12f : 0.07f, sel ? 0.06f : 0.08f, 0.96f);
      ui.frame(x, cy, cw, ch, 2, sel ? 0.94f : (hov ? 0.42f : 0.18f), sel ? 0.65f : (hov ? 0.30f : 0.21f), sel ? 0.24f : 0.24f);
      ui.textCentered(x + cw * 0.5f, cy + 22, locked ? "UNDER CONSTRUCTION" : "FIND KEYS", locked ? 1.8f : 2.2f,
                      locked ? 0.55f : (sel ? 0.96f : 0.70f), locked ? 0.58f : (sel ? 0.80f : 0.74f), locked ? 0.62f : (sel ? 0.48f : 0.78f));
      const char* lines[3];
      if(locked){ lines[0] = "THIS MODE IS STILL"; lines[1] = "BEING BUILT. IT OPENS"; lines[2] = "IN A LATER UPDATE."; }
      else { lines[0] = "KEYS ARE SCATTERED ACROSS A"; lines[1] = "HUGE MAZE. COLLECT EVERY ONE,"; lines[2] = "THEN REACH THE DOOR."; }
      for(int l = 0; l < 3; l++)
        ui.textCentered(x + cw * 0.5f, cy + 86 + l * 26, lines[l], 1.25f, locked ? 0.38f : 0.56f, locked ? 0.40f : 0.60f, locked ? 0.44f : 0.66f);
      ui.textCentered(x + cw * 0.5f, cy + ch - 44, locked ? "LOCKED" : "PLAY", 1.6f,
                      locked ? 0.34f : (sel ? 0.96f : 0.55f), locked ? 0.36f : (sel ? 0.78f : 0.58f), locked ? 0.40f : (sel ? 0.45f : 0.62f));
    }
    ui.textTrackedCentered(W * 0.5f, H - 74, "CLICK A MODE", 0.95f, 1.6f, 0.45f, 0.42f, 0.40f);
    ui.textTrackedCentered(W * 0.5f, H - 44, "ESC - BACK", 0.95f, 1.6f, 0.45f, 0.42f, 0.40f);
  } else if(state == 3){
    screenBg(W, H, 1.0f);
    ui.textTrackedCentered(W * 0.5f, 26, "SELECT DIFFICULTY", 1.9f, 5.0f, 0.88f, 0.85f, 0.81f);
    const Diff& d = DIFFS[diffSel];
    snprintf(buf, sizeof buf, "%d KEYS   %d HUNTER%s", d.keys, d.monsters, d.monsters == 1 ? "" : "S");
    ui.textCentered(W * 0.5f, 58, buf, 1.4f, 0.55f, 0.60f, 0.66f);
    float cw = 170, gap = 12, total = 6 * cw + 5 * gap;
    float x0 = (W - total) * 0.5f;
    for(int i = 0; i < 6; i++){
      float x = x0 + i * (cw + gap), y = 96;
      bool hov = hit(x, y, cw, 74);
      if(hov) diffSel = i;
      if(hov && clickNow) diffSel = i;
      bool sel = (i == diffSel);
      ui.quad(x, y, cw, 74, sel ? 0.22f : 0.08f, sel ? 0.16f : 0.09f, sel ? 0.07f : 0.10f, 0.96f);
      ui.frame(x, y, cw, 74, 2, sel ? 0.94f : 0.20f, sel ? 0.65f : 0.23f, sel ? 0.24f : 0.26f);
      ui.textCentered(x + cw * 0.5f, y + 14, DIFFS[i].label, 1.5f, sel ? 0.96f : 0.62f, sel ? 0.80f : 0.66f, sel ? 0.48f : 0.70f);
      snprintf(buf, sizeof buf, "%d keys", DIFFS[i].keys);
      ui.textCentered(x + cw * 0.5f, y + 40, buf, 1.3f, 0.55f, 0.58f, 0.62f);
      snprintf(buf, sizeof buf, "%d hunter%s", DIFFS[i].monsters, DIFFS[i].monsters == 1 ? "" : "s");
      ui.textCentered(x + cw * 0.5f, y + 56, buf, 1.2f, 0.42f, 0.45f, 0.50f);
    }
    // maze preview: walls, spawn, exit, keys
    float ps = std::min((H - 330.0f) / maze.H, (W - 120.0f) / maze.W);
    float px = (W - maze.W * ps) * 0.5f, py = 186;
    ui.quad(px - 6, py - 6, maze.W * ps + 12, maze.H * ps + 12, 0.03f, 0.04f, 0.05f, 0.9f);
    for(int z = 0; z < maze.H; z++)
      for(int x = 0; x < maze.W; x++){
        if(maze.grid[maze.idx(x, z)] != 1) continue;
        ui.quad(px + x * ps, py + z * ps, ps + 0.6f, ps + 0.6f, 0.16f, 0.20f, 0.26f, 1.0f);
      }
    ui.quad(px + maze.spawnX * ps, py + maze.spawnZ * ps, ps * 1.6f, ps * 1.6f, 0.25f, 0.75f, 0.95f, 1.0f);
    ui.quad(px + maze.exitX * ps, py + maze.exitZ * ps, ps * 1.6f, ps * 1.6f, 0.90f, 0.30f, 0.25f, 1.0f);
    for(int i = 0; i < d.keys && i < (int)maze.keyCells.size(); i++){
      int c = maze.keyCells[i];
      ui.quad(px + (c % maze.W) * ps, py + (c / maze.W) * ps, ps, ps, 0.95f, 0.72f, 0.25f, 1.0f);
    }
    if(menuButton(W * 0.5f, H - 76, 300, 50, "ENTER THE MAZE", "", 1)) startRun(true);
    if(menuButton(W * 0.5f, H - 130, 300, 40, "BACK", "", 2)) state = 9;
  } else if(state == 6){
    drawSettings();
  } else if(state == 8){
    ui.quad(0, 0, (float)W, (float)H, 0.012f, 0.016f, 0.022f, 0.94f);
    ui.textCentered(W * 0.5f, 30, "CONTROLS", 3.0f, 0.92f, 0.94f, 0.96f);
    ui.textCentered(W * 0.5f, 84, "REBIND ANY OF THESE IN SETTINGS > CONTROLS", 1.3f, 0.50f, 0.55f, 0.60f);
    char kb[32];
    for(int i = 0; i < A_COUNT; i++){
      float y = 130.0f + i * 30.0f;
      ui.text(W * 0.5f - 320, y, ACTION_LABELS[i], 1.5f, 0.66f, 0.70f, 0.74f);
      ui.text(W * 0.5f + 40, y, Settings::keyName(st.keys[i], kb, sizeof kb), 1.5f, 0.94f, 0.78f, 0.45f);
    }
    if(menuButton(W * 0.5f, H - 74, 220, 40, "BACK", "", 2)) state = 0;
    ui.textTrackedCentered(W * 0.5f, H - 22, "F1 FROM THE MENU", 0.95f, 1.6f, 0.40f, 0.38f, 0.36f);
  } else if(state == 1 || state == 2){
    ui.quad(18, 16, 210, 56, 0.05f, 0.06f, 0.07f, 0.72f);
    ui.text(28, 34, "KEYS", 1.5f, 0.62f, 0.68f, 0.74f);
    snprintf(buf, sizeof buf, "%d / %d", keysTaken, keysNeeded);
    ui.text(28, 52, buf, 2.0f, 0.94f, 0.95f, 0.96f);
    ui.quad(18, 82, 210, 62, 0.05f, 0.06f, 0.07f, 0.72f);
    ui.text(28, 100, keysTaken >= keysNeeded ? "THE DOOR IS OPEN" : "SEARCH THE MAZE", 1.5f, 0.90f, 0.85f, 0.72f);
    ui.text(28, 120, keysTaken >= keysNeeded ? "GET TO THE EXIT" : "THEN REACH THE EXIT", 1.5f, 0.62f, 0.66f, 0.70f);
    ui.quad(18, 154, 130, 44, 0.05f, 0.06f, 0.07f, 0.72f);
    ui.text(28, 172, "TIME", 1.5f, 0.62f, 0.68f, 0.74f);
    snprintf(buf, sizeof buf, "%02d:%02d", (int)timeSec / 60, (int)timeSec % 60);
    ui.text(28, 188, buf, 2.0f, 0.94f, 0.95f, 0.96f);
    if(st.showFps){
      snprintf(buf, sizeof buf, "%d FPS", (int)(fps + 0.5f));
      ui.text(W - 216, 96, buf, 1.5f, 0.70f, 0.85f, 0.55f);
    }
    ui.quad(W - 228, 16, 210, 52, 0.05f, 0.06f, 0.07f, 0.72f);
    ui.text(W - 216, 34, "FLASHLIGHT", 1.5f, 0.62f, 0.68f, 0.74f);
    ui.quad(W - 216, 50, 186, 8, 0.12f, 0.14f, 0.16f, 1.0f);
    ui.quad(W - 216, 50, 186 * battery, 8, 0.55f, 0.80f, 0.35f, 1.0f);
    if(nearNote >= 0 && !noteOpen && !hidden)
      ui.textCentered(W * 0.5f, H * 0.5f + 43, "CLICK - READ THE NOTE", 1.4f, 0.90f, 0.85f, 0.60f);
    if(nearDoor && keysTaken >= keysNeeded && !doorOpen && !keypadOpen)
      ui.textCentered(W * 0.5f, H * 0.5f + 70, "CLICK - ENTER THE CODE", 1.4f, 0.90f, 0.85f, 0.60f);
    if(codeKnown){
      snprintf(buf, sizeof buf, "CODE %s", exitCode.c_str());
      ui.quad(18, 216, 150, 34, 0.05f, 0.06f, 0.07f, 0.72f);
      ui.text(28, 226, buf, 1.6f, 0.90f, 0.85f, 0.55f);
    }
    ui.text(W - 200, 24, "TAB - MAP", 1.2f, 0.45f, 0.50f, 0.55f);
    // danger vignette: red edges that thicken as a hunter closes in or sees you
    if(danger > 0.02f){
      float a = clampf(danger, 0.0f, 1.0f);
      int bands = 5;
      for(int b2 = 0; b2 < bands; b2++){
        float t2 = 1.0f - (float)b2 / (float)bands;
        float th = 18.0f + 54.0f * t2;
        float al = a * 0.11f * (1.0f - (float)b2 / (float)bands);
        ui.quad(0, 0, (float)W, th, 0.55f, 0.06f, 0.05f, al);
        ui.quad(0, H - th, (float)W, th, 0.55f, 0.06f, 0.05f, al);
        ui.quad(0, 0, th, (float)H, 0.55f, 0.06f, 0.05f, al);
        ui.quad(W - th, 0, th, (float)H, 0.55f, 0.06f, 0.05f, al);
      }
    }
    bool chasing = false;
    for(auto& mn : monsters) if(mn.state == 1) chasing = true;
    if(chasing) ui.textCentered(W * 0.5f, 92, "IT SEES YOU - RUN", 1.7f, 0.95f, 0.30f, 0.26f);
    // noise meter
    {
      float nw = 200.0f, nx = (W - nw) * 0.5f, ny = (float)H - 46.0f;
      ui.text(nx - 62, ny - 2, "NOISE", 1.2f, 0.55f, 0.58f, 0.62f);
      ui.quad(nx, ny, nw, 10, 0.10f, 0.11f, 0.13f, 0.85f);
      float f = clampf(noiseLevel, 0.0f, 1.0f);
      ui.quad(nx, ny, nw * f, 10, 0.30f + 0.60f * f, 0.72f - 0.45f * f, 0.30f - 0.18f * f, 0.95f);
    }
    // toasts, newest at the top
    {
      float ty = 130.0f;
      for(auto& t : toasts){
        float fade = t.t > 2.4f ? clampf(1.0f - (t.t - 2.4f) / 0.8f, 0.0f, 1.0f) : 1.0f;
        ui.textCentered(W * 0.5f, ty, t.text.c_str(), 1.4f, 0.92f * fade, 0.86f * fade, 0.62f * fade);
        ty += 26.0f;
      }
    }
    // paper overlays
    if(noteOpen && noteIdx >= 0){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.02f, 0.02f, 0.72f);
      float pw = 520, ph = 320, px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
      ui.quad(px, py, pw, ph, 0.86f, 0.82f, 0.70f, 1.0f);
      ui.frame(px, py, pw, ph, 2, 0.55f, 0.50f, 0.40f);
      ui.text(px + 30, py + 26, "NOTE", 1.6f, 0.30f, 0.24f, 0.18f);
      const std::string& t = notes[noteIdx].text;
      float ly = py + 66;
      size_t start = 0;
      while(start <= t.size()){
        size_t nl = t.find('\n', start);
        std::string line = t.substr(start, (nl == std::string::npos ? t.size() : nl) - start);
        if(!line.empty()) ui.text(px + 30, ly, line.c_str(), 1.5f, 0.20f, 0.16f, 0.12f);
        ly += 24;
        if(nl == std::string::npos) break;
        start = nl + 1;
      }
      ui.textCentered(W * 0.5f, py + ph - 30, "CLICK OR ESC - PUT IT DOWN", 1.3f, 0.40f, 0.34f, 0.26f);
    }
    if(mapOpen){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.02f, 0.02f, 0.30f);
      float msz = std::min((float)H - 190.0f, (float)W - 380.0f);
      float ps2 = msz / (float)std::max(maze.W, maze.H);
      float mx0 = (W - maze.W * ps2) * 0.5f, my0 = 100.0f;
      ui.quad(mx0 - 10, my0 - 10, maze.W * ps2 + 20, maze.H * ps2 + 20, 0.80f, 0.76f, 0.64f, 0.93f);
      for(int z = 0; z < maze.H; z++)
        for(int x = 0; x < maze.W; x++){
          if(maze.grid[maze.idx(x, z)] != 1) continue;
          ui.quad(mx0 + x * ps2, my0 + z * ps2, ps2 + 0.5f, ps2 + 0.5f, 0.28f, 0.25f, 0.20f, 1.0f);
        }
      for(auto& k : keys) if(!k.taken)
        ui.quad(mx0 + (k.x / CELL) * ps2, my0 + (k.z / CELL) * ps2, ps2, ps2, 0.85f, 0.65f, 0.15f, 1.0f);
      ui.quad(mx0 + maze.exitX * ps2, my0 + maze.exitZ * ps2, ps2 * 1.5f, ps2 * 1.5f, 0.75f, 0.12f, 0.10f, 1.0f);
      ui.quad(mx0 + (pos.x / CELL) * ps2 - 2, my0 + (pos.z / CELL) * ps2 - 2, ps2 + 4, ps2 + 4, 0.10f, 0.20f, 0.55f, 1.0f);
      ui.textTrackedCentered(W * 0.5f, my0 + maze.H * ps2 + 20.0f, "TAB OR ESC - FOLD IT UP   -   YOU KEEP MOVING", 0.95f, 1.4f, 0.62f, 0.58f, 0.52f);
    }
    if(keypadOpen){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.02f, 0.02f, 0.80f);
      float pw = 360, ph = 300, px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
      ui.quad(px, py, pw, ph, 0.10f, 0.11f, 0.12f, 1.0f);
      ui.frame(px, py, pw, ph, 2, 0.45f, 0.48f, 0.50f);
      ui.textCentered(W * 0.5f, py + 22, "EXIT KEYPAD", 1.8f, 0.85f, 0.88f, 0.90f);
      ui.quad(px + 60, py + 56, pw - 120, 44, 0.03f, 0.12f, 0.06f, 1.0f);
      ui.textCentered(W * 0.5f, py + 68, keypadBuf.empty() ? "_ _ _ _" : keypadBuf.c_str(), 2.2f, 0.55f, 0.95f, 0.60f);
      const char* krows[4] = { "1 2 3", "4 5 6", "7 8 9", "C 0 ENTER" };
      for(int r = 0; r < 4; r++)
        ui.textCentered(W * 0.5f, py + 124 + r * 34, krows[r], 1.8f, 0.70f, 0.74f, 0.78f);
      ui.textCentered(W * 0.5f, py + ph - 34, "TYPE THE CODE - ESC - STEP BACK", 1.2f, 0.50f, 0.54f, 0.58f);
    }
    if(enc.active){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.01f, 0.01f, 0.55f);
      ui.textCentered(W * 0.5f, H * 0.20f, "IT KNOWS YOU ARE IN THERE", 2.2f, 0.92f, 0.30f, 0.26f);
      ui.textCentered(W * 0.5f, H * 0.28f, enc.listening ? "IT IS LISTENING - HOLD YOUR BREATH" : "BREATHE...",
                      1.6f, enc.listening ? 0.95f : 0.50f, enc.listening ? 0.30f : 0.72f, enc.listening ? 0.28f : 0.42f);
      ui.text(W * 0.5f - 220, H * 0.40f, "BREATH", 1.3f, 0.62f, 0.68f, 0.74f);
      ui.quad(W * 0.5f - 120, H * 0.40f, 340, 14, 0.10f, 0.11f, 0.13f, 1.0f);
      ui.quad(W * 0.5f - 120, H * 0.40f, 340 * (enc.breath / 100.0f), 14, 0.35f, 0.72f, 0.45f, 1.0f);
      ui.text(W * 0.5f - 220, H * 0.46f, "SUSPICION", 1.3f, 0.62f, 0.68f, 0.74f);
      ui.quad(W * 0.5f - 120, H * 0.46f, 340, 14, 0.10f, 0.11f, 0.13f, 1.0f);
      ui.quad(W * 0.5f - 120, H * 0.46f, 340 * (enc.susp / 100.0f), 14, 0.85f, 0.28f, 0.22f, 1.0f);
      ui.textCentered(W * 0.5f, H * 0.55f, "HOLD THE JUMP KEY TO HOLD YOUR BREATH", 1.3f, 0.55f, 0.58f, 0.62f);
    }
    if(nearVent){
      ui.quad(W * 0.5f - 200, H * 0.5f + 34, 400, 30, 0.05f, 0.06f, 0.07f, 0.78f);
      if(!enc.active) ui.textCentered(W * 0.5f, H * 0.5f + 43, hidden ? "CLICK - LEAVE THE VENT" : "CLICK - HIDE IN THE VENT", 1.4f, 0.90f, 0.85f, 0.60f);
    }
    if(hidden){
      ui.quad(W * 0.5f - 90, 16, 180, 34, 0.06f, 0.10f, 0.08f, 0.85f);
      ui.textCentered(W * 0.5f, 27, "HIDDEN", 1.6f, 0.55f, 0.90f, 0.62f);
    }
    if(st.crosshair){
      ui.quad(W * 0.5f - 1, H * 0.5f - 7, 2, 14, 0.85f, 0.87f, 0.9f, 0.8f);
      ui.quad(W * 0.5f - 7, H * 0.5f - 1, 14, 2, 0.85f, 0.87f, 0.9f, 0.8f);
    }
    if(state == 2){
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.025f, 0.035f, 0.84f);
      titleBlock(W * 0.5f, H * 0.10f, "PAUSED", "THE HUNTERS ARE STILL MOVING");
      const char* pitems[4] = { "RESUME", "SETTINGS", "RESTART", "MAIN MENU" };
      for(int i = 0; i < 4; i++){
        float y = H * 0.40f + (float)i * 62.0f;
        bool hov = hit(W * 0.5f - 150, y, 300, 50);
        if(hov) pauseSel = i;
        if(menuButton(W * 0.5f, y, 300, 50, pitems[i], "", i == 0 ? 1 : 0, pauseSel == i && !hov)){
          if(i == 0) state = 1;
          else if(i == 1){ setTab = 0; setRow = 0; rebindAction = -1; settingsReturn = 2; state = 6; }
          else if(i == 2) startRun(false);
          else state = 0;
        }
        continue;
        bool sel = (pauseSel == i);
        ui.quad(W * 0.5f - 170, y, 340, 50, sel ? 0.20f : 0.09f, sel ? 0.15f : 0.10f, sel ? 0.06f : 0.11f, 0.95f);
        ui.frame(W * 0.5f - 170, y, 340, 50, 2, sel ? 0.94f : 0.22f, sel ? 0.65f : 0.25f, sel ? 0.24f : 0.27f);
        ui.textCentered(W * 0.5f, y + 18, pitems[i], 2.0f, sel ? 0.96f : 0.60f, sel ? 0.78f : 0.64f, sel ? 0.45f : 0.68f);
      }
      ui.textTrackedCentered(W * 0.5f, H - 40, "CLICK OR USE THE ARROWS", 0.95f, 1.6f, 0.42f, 0.40f, 0.38f);
    }
  } else {
    ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.025f, 0.035f, 0.88f);
    bool win = (state == 4);
    ui.textCentered(W * 0.5f, H * 0.20f, win ? "YOU ESCAPED" : "IT FOUND YOU", 5.0f,
                    win ? 0.55f : 0.85f, win ? 0.92f : 0.25f, win ? 0.55f : 0.20f);
    snprintf(buf, sizeof buf, "TIME %02d:%02d", (int)timeSec / 60, (int)timeSec % 60);
    ui.textCentered(W * 0.5f, H * 0.33f, buf, 2.0f, 0.92f, 0.93f, 0.94f);
    snprintf(buf, sizeof buf, "DIFFICULTY %s", DIFFS[diffSel].label);
    ui.textCentered(W * 0.5f, H * 0.385f, buf, 1.5f, 0.62f, 0.66f, 0.70f);
    snprintf(buf, sizeof buf, "KEYS %d / %d", keysTaken, keysNeeded);
    ui.textCentered(W * 0.5f, H * 0.425f, buf, 1.5f, 0.62f, 0.66f, 0.70f);
    if(win && newBest) ui.textCentered(W * 0.5f, H * 0.475f, "NEW BEST TIME", 1.6f, 0.95f, 0.78f, 0.35f);
    const char* eitems[2] = { win ? "PLAY AGAIN" : "RESTART", "MAIN MENU" };
    for(int i = 0; i < 2; i++){
      float y = H * 0.55f + (float)i * 62.0f;
      bool hov = hit(W * 0.5f - 150, y, 300, 50);
      if(hov) endSel = i;
      if(menuButton(W * 0.5f, y, 300, 50, eitems[i], "", i == 0 ? 1 : 0, endSel == i && !hov)){
        if(i == 0) startRun(false);
        else state = 0;
      }
      continue;
      bool sel = (endSel == i);
      ui.quad(W * 0.5f - 170, y, 340, 50, sel ? 0.20f : 0.09f, sel ? 0.15f : 0.10f, sel ? 0.06f : 0.11f, 0.95f);
      ui.frame(W * 0.5f - 170, y, 340, 50, 2, sel ? 0.94f : 0.22f, sel ? 0.65f : 0.25f, sel ? 0.24f : 0.27f);
      ui.textCentered(W * 0.5f, y + 18, eitems[i], 2.0f, sel ? 0.96f : 0.60f, sel ? 0.78f : 0.64f, sel ? 0.45f : 0.68f);
    }
  }
  ui.flush(RW, RH);
}

void Game::buildPreview(){
  // the maze the difficulty screen shows is the maze the run uses
  runSeed = 0xC0FFEEu + (uint32_t)(time(nullptr) & 0xffff);
  buildWorld(runSeed);
  state = 3;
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
  // the exit cell has one open side: that corridor is the way in, so the door faces it
  doorYaw = 0.0f;
  {
    static const int nbx[4] = { 1, -1, 0, 0 }, nbz[4] = { 0, 0, 1, -1 };
    for(int k = 0; k < 4; k++){
      if(!maze.isWall(maze.exitX + nbx[k], maze.exitZ + nbz[k])){
        if(nbx[k] != 0) doorYaw = 1.5707964f;   // corridor runs along X: face the door that way
        break;
      }
    }
  }
  doorOpen = false;
  monsters.clear();
  for(int i = 0; i < d.monsters && i < (int)maze.monsterCells.size(); i++){
    int c = maze.monsterCells[i];
    Monster mn;
    mn.x = (c % maze.W + 0.5f) * CELL;
    mn.z = (c / maze.W + 0.5f) * CELL;
    mn.speed = d.patrol;
    monsters.push_back(mn);
  }
  vents.clear();
  for(int z = 1; z < maze.H - 1 && (int)vents.size() < d.vents; z++)
    for(int x = 1; x < maze.W - 1 && (int)vents.size() < d.vents; x++){
      if(maze.isWall(x, z)) continue;
      int open = (!maze.isWall(x - 1, z)) + (!maze.isWall(x + 1, z)) + (!maze.isWall(x, z - 1)) + (!maze.isWall(x, z + 1));
      if(open != 1) continue;
      bool tooClose = false;
      for(auto& v : vents){
        float ddx = v.x - (x + 0.5f) * CELL, ddz = v.z - (z + 0.5f) * CELL;
        if(ddx * ddx + ddz * ddz < 8.0f * 8.0f) tooClose = true;
      }
      if(tooClose) continue;
      {
        int sdx = x - maze.spawnX, sdz = z - maze.spawnZ;
        if(sdx * sdx + sdz * sdz < 9) continue;   // never on or beside the spawn
      }
      vents.push_back(Vent{ (x + 0.5f) * CELL, (z + 0.5f) * CELL });
    }
  // battery pickups, spread out on open floor away from the spawn
  batteries.clear();
  {
    int want = d.batteries;
    for(int tries = 0; tries < 4000 && (int)batteries.size() < want; tries++){
      int x = 1 + rand() % (maze.W - 2), z = 1 + rand() % (maze.H - 2);
      if(maze.isWall(x, z)) continue;
      int sdx = x - maze.spawnX, sdz = z - maze.spawnZ;
      if(sdx * sdx + sdz * sdz < 16) continue;
      bool near = false;
      for(auto& b : batteries){
        float ddx = b.x - (x + 0.5f) * CELL, ddz = b.z - (z + 0.5f) * CELL;
        if(ddx * ddx + ddz * ddz < 6.0f * 6.0f){ near = true; break; }
      }
      if(near) continue;
      batteries.push_back(Battery{ (x + 0.5f) * CELL, (z + 0.5f) * CELL, false });
    }
  }
  // notes on the floor; one of them carries the exit code
  notes.clear();
  exitCode = std::to_string(1000 + rand() % 9000);
  codeKnown = false; noteOpen = mapOpen = keypadOpen = false; noteIdx = -1; keypadBuf.clear();
  {
    char cb[128];
    snprintf(cb, sizeof cb, "THE EXIT CODE IS %s.\n\nFOUR DIGITS ON THE KEYPAD BESIDE THE DOOR.\nNO CODE, NO WAY OUT.", exitCode.c_str());
    const char* other[2] = {
      "DAY 11.\n\nIT DOES NOT SEE WELL IN THE DARK,\nBUT IT HEARS EVERY STEP YOU TAKE.\n\nWALK SLOWLY. CROUCH WHEN YOU CAN.",
      "DAY 19.\n\nTHE VENTS ARE SAFE UNTIL IT STOPS\nAND LISTENS. THEN HOLD YOUR BREATH\nAND DO NOT MOVE A MUSCLE."
    };
    int made = 0;
    for(int tries = 0; tries < 4000 && made < 3; tries++){
      int x = 1 + rand() % (maze.W - 2), z = 1 + rand() % (maze.H - 2);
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
    m.x = pos.x + ((float)(rand() % 1000) / 1000.0f - 0.5f) * 12.0f;
    m.z = pos.z + ((float)(rand() % 1000) / 1000.0f - 0.5f) * 12.0f;
    m.y = 0.4f + ((float)(rand() % 1000) / 1000.0f) * 2.2f;
    m.vy = 0.03f + ((float)(rand() % 1000) / 1000.0f) * 0.05f;
    m.ph = (float)(rand() % 1000) / 1000.0f * 6.28f;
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
  p = pl;
  ui.init();
  worldProg = uiLink(WORLD_VS, WORLD_FS);
  propProg = uiLink(PROP_VS, WORLD_FS);
  skyProg = uiLink(SKY_VS, SKY_FS);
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
  g_assetRoot = p->assetRoot();
  floorTex = texFromFile("assets/textures/floor.jpg", makeFloorTexture());
  wallTex = texFromFile("assets/textures/wall.jpg", makeWallTexture());
  metalTex = texFromFile("assets/textures/metal.jpg", wallTex);
  objLoad(g_assetRoot + "assets/models/key.obj", mKey);
  objLoad(g_assetRoot + "assets/models/door.obj", mDoor);
  objLoad(g_assetRoot + "assets/models/battery.obj", mBattery);
  objLoad(g_assetRoot + "assets/models/can.obj", mCan);
  objLoad(g_assetRoot + "assets/models/grate.obj", mGrate);
  objLoad(g_assetRoot + "assets/models/keypad.obj", mKeypad);
  objLoad(g_assetRoot + "assets/models/note.obj", mNote);
  objLoad(g_assetRoot + "assets/models/skeleton.obj", monMesh[0]);
  objLoad(g_assetRoot + "assets/models/bat.obj", monMesh[1]);
  objLoad(g_assetRoot + "assets/models/slime.obj", monMesh[2]);
  skelLoad(g_assetRoot + "assets/models/hunter.skel", skelHunter);
  skelLoad(g_assetRoot + "assets/models/bat.skel", skelBat);
  skelLoad(g_assetRoot + "assets/models/slime.skel", skelSlime);
  hunterTex = texFromFile("assets/models/hunter.png", metalTex);
  {
    const unsigned char wpx[4] = { 255, 255, 255, 255 };
    whiteTex = texFromPixels(1, 1, wpx);
  }
  usedAssets = (g_assetRoot.size() > 0);
  ui.loadFont((g_assetRoot + "assets/font.ttf").c_str());
  if(!getenv("MAZE_NO_AUDIO")) audio.init((g_assetRoot + "assets/audio").c_str());
  cfgPath = g_assetRoot + "settings.cfg";
  if(!p->headless()) st.load(cfgPath);
  if(st.full) p->setFullscreen(true);   // remembered from last time
  st.clampAll();
  audio.setVolumes(st.volume, st.sfxVol, st.monVol);
  buildWorld(1234567u);
}

void Game::saveCfg(){
  if(p->headless() && !getenv("MAZE_ALLOW_SAVE")) return;
  st.clampAll();
  st.save(cfgPath);
}

static int tabRows(int tab){
  switch(tab){
    case 0: return 9;   // preset, render scale, GUI scale, distance, fov, brightness, antialiasing, fullscreen, reset
    case 1: return 4;   // master, effects, monster, test
    case 2: return A_COUNT + 2;   // bindings, sensitivity, invert
    default: return 4;  // bob, crosshair, fps, reset
  }
}

void Game::settingsInput(){
  int rows = tabRows(setTab);
  if(rebindAction >= 0){
    if(p->in.pressed[KEY_ESC]){ rebindAction = -1; return; }
    for(int c = 0; c < 512; c++) if(p->in.pressed[c]){ st.bind(rebindAction, c); rebindAction = -1; saveCfg(); return; }
    for(int b = 0; b < 3; b++) if(p->in.mousePressed[b]){ st.bind(rebindAction, -(b + 1)); rebindAction = -1; saveCfg(); return; }
    return;
  }
  if(p->in.pressed[KEY_TAB]){ setTab = (setTab + 1) % 4; setRow = 0; return; }
  if(p->in.pressed[KEY_ESC]){ st.clampAll(); saveCfg(); state = settingsReturn; return; }
  if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) setRow = (setRow + 1) % rows;
  if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) setRow = (setRow + rows - 1) % rows;
  int dir = 0;
  if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D]) dir = 1;
  if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A]) dir = -1;
  bool enter = p->in.pressed[KEY_ENTER];
  if(uiClickRow >= 0){ setRow = uiClickRow; uiClickRow = -1; enter = true; }

  if(setTab == 0){
    if(setRow == 0 && dir){ st.applyPreset(st.preset + dir); saveCfg(); }
    else if(setRow == 1 && dir){ st.scale = clampf(st.scale + dir * 0.05f, 0.40f, 1.0f); saveCfg(); }
    else if(setRow == 2 && dir){ st.uiScale = clampf(st.uiScale + dir * 0.05f, 0.75f, 1.50f); saveCfg(); }
    else if(setRow == 3 && dir){ st.fogFar = clampf(st.fogFar + dir * 2.0f, 16.0f, 60.0f); saveCfg(); }
    else if(setRow == 4 && dir){ st.fov = clampf(st.fov + dir * 1.0f, 60.0f, 100.0f); saveCfg(); }
    else if(setRow == 5 && dir){ st.brightness = clampf(st.brightness + dir * 0.05f, 0.50f, 1.80f); saveCfg(); }
    else if(setRow == 6 && (enter || dir)){ st.aa = st.aa ? 0 : 1; saveCfg(); }
    else if(setRow == 7 && (enter || dir)){ st.full = !st.full; p->setFullscreen(st.full); st.full = p->fullscreen(); saveCfg(); }
    else if(setRow == 8 && enter){ st.defaults(); p->setFullscreen(false); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
  } else if(setTab == 1){
    if(setRow == 0 && dir){ st.volume = (int)clampf((float)st.volume + dir * 5, 0, 100); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
    else if(setRow == 1 && dir){ st.sfxVol = (int)clampf((float)st.sfxVol + dir * 5, 0, 100); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
    else if(setRow == 2 && dir){ st.monVol = (int)clampf((float)st.monVol + dir * 5, 0, 100); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
    else if(setRow == 3 && enter){ audio.test(); }
  } else if(setTab == 2){
    if(setRow < A_COUNT){ if(enter) rebindAction = setRow; }
    else if(setRow == A_COUNT && dir){ st.sens = clampf(st.sens + dir * 5.0f, 20.0f, 200.0f); saveCfg(); }
    else if(setRow == A_COUNT + 1 && (enter || dir)){ st.invertY = !st.invertY; saveCfg(); }
  } else {
    if(setRow == 0 && (enter || dir)){ st.bob = !st.bob; saveCfg(); }
    else if(setRow == 1 && (enter || dir)){ st.crosshair = !st.crosshair; saveCfg(); }
    else if(setRow == 2 && (enter || dir)){ st.showFps = !st.showFps; saveCfg(); }
    else if(setRow == 3 && enter){ st.defaults(); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
  }
}

void Game::drawSettings(){
  int RW = p->width, RH = p->height;
  float W = (float)RW / st.uiScale, H = (float)RH / st.uiScale;
  ui.setScale(st.uiScale);
  char buf[160], kb[32];
  screenBg(W, H, 1.0f);
  ui.textTrackedCentered(W * 0.5f, 20, "SETTINGS", 2.0f, 6.0f, 0.88f, 0.85f, 0.81f);
  snprintf(buf, sizeof buf, "%d FPS", (int)(fps + 0.5f));
  ui.text(W - 160, 30, buf, 1.4f, 0.55f, 0.70f, 0.50f);

  const char* tabs[4] = { "GRAPHICS", "AUDIO", "CONTROLS", "GAMEPLAY" };
  float tw = 190, gap = 10, total = 4 * tw + 3 * gap, tx0 = (W - total) * 0.5f;
  for(int i = 0; i < 4; i++){
    float x = tx0 + i * (tw + gap);
    bool hovT = hit(x, 62, tw, 40);
    if(hovT && clickNow){ setTab = i; setRow = 0; }
    bool on = (setTab == i);
    ui.quad(x, 62, tw, 40, on ? 0.20f : (hovT ? 0.12f : 0.07f), on ? 0.15f : (hovT ? 0.10f : 0.08f), on ? 0.06f : 0.10f, 0.95f);
    ui.frame(x, 62, tw, 40, 2, on ? 0.94f : 0.20f, on ? 0.65f : 0.24f, on ? 0.24f : 0.27f);
    ui.textCentered(x + tw * 0.5f, 74, tabs[i], 1.5f, on ? 0.96f : 0.62f, on ? 0.80f : 0.66f, on ? 0.48f : 0.70f);
  }

  int rows = tabRows(setTab);
  // the row block is as wide as the virtual canvas allows, so a big GUI scale does not run off the side
  float rowW = std::min(920.0f, W - 40.0f);
  float rowL = (W - rowW) * 0.5f;
  float rh = std::min(40.0f, (H - 230.0f) / (float)rows);
  float y0 = 118.0f;
  for(int r = 0; r < rows; r++){
    float y = y0 + r * rh;
    bool hovRow = hit(rowL, y - 6, rowW, rh - 4);
    if(hovRow) setRow = r;
    bool sel = (r == setRow);
    if(sel) ui.quad(rowL, y - 6, rowW, rh - 4, 0.10f, 0.12f, 0.10f, hovRow ? 0.95f : 0.85f);
    const char* label = "";
    char val[96] = "";
    float slider = -1.0f;   // 0..1 when the row is a slider
    if(setTab == 0){
      const char* lb[9] = { "QUALITY PRESET", "RENDER SCALE", "GUI SCALE", "VIEW DISTANCE", "FIELD OF VIEW", "BRIGHTNESS", "ANTIALIASING", "FULLSCREEN", "RESET DEFAULTS" };
      label = lb[r];
      if(r == 0) snprintf(val, sizeof val, "%s", PRESET_NAMES[st.preset]);
      else if(r == 1){ snprintf(val, sizeof val, "%d%%", (int)(st.scale * 100 + 0.5f)); slider = (st.scale - 0.40f) / 0.60f; }
      else if(r == 2){ snprintf(val, sizeof val, "%d%%", (int)(st.uiScale * 100 + 0.5f)); slider = (st.uiScale - 0.75f) / 0.75f; }
      else if(r == 3){ snprintf(val, sizeof val, "%d m", (int)(st.fogFar + 0.5f)); slider = (st.fogFar - 16.0f) / 44.0f; }
      else if(r == 4){ snprintf(val, sizeof val, "%d deg", (int)(st.fov + 0.5f)); slider = (st.fov - 60.0f) / 40.0f; }
      else if(r == 5){ snprintf(val, sizeof val, "%d%%", (int)(st.brightness * 100 + 0.5f)); slider = (st.brightness - 0.50f) / 1.30f; }
      else if(r == 6) snprintf(val, sizeof val, "%s", st.aa ? "ON (4x MSAA)" : "OFF");
      else if(r == 7) snprintf(val, sizeof val, "%s", st.full ? "ON (F11)" : "OFF (F11)");
      else snprintf(val, sizeof val, "CLICK TO RESET");
    } else if(setTab == 1){
      const char* lb[4] = { "MASTER VOLUME", "EFFECTS VOLUME", "MONSTER VOLUME", "PLAY A TEST SOUND" };
      label = lb[r];
      if(r == 0){ snprintf(val, sizeof val, "%d%%", st.volume); slider = st.volume / 100.0f; }
      else if(r == 1){ snprintf(val, sizeof val, "%d%%", st.sfxVol); slider = st.sfxVol / 100.0f; }
      else if(r == 2){ snprintf(val, sizeof val, "%d%%", st.monVol); slider = st.monVol / 100.0f; }
      else snprintf(val, sizeof val, "ENTER TO PLAY");
    } else if(setTab == 2){
      if(r < A_COUNT){
        label = ACTION_LABELS[r];
        snprintf(val, sizeof val, "%s", (rebindAction == r) ? "PRESS A KEY..." : Settings::keyName(st.keys[r], kb, sizeof kb));
      } else if(r == A_COUNT){
        label = "MOUSE SENSITIVITY";
        snprintf(val, sizeof val, "%d%%", (int)(st.sens + 0.5f));
        slider = (st.sens - 20.0f) / 180.0f;
      } else {
        label = "INVERT LOOK Y";
        snprintf(val, sizeof val, "%s", st.invertY ? "ON" : "OFF");
      }
    } else {
      const char* lb[4] = { "HEAD BOB", "CROSSHAIR", "SHOW FPS", "RESET DEFAULTS" };
      label = lb[r];
      if(r == 0) snprintf(val, sizeof val, "%s", st.bob ? "ON" : "OFF");
      else if(r == 1) snprintf(val, sizeof val, "%s", st.crosshair ? "ON" : "OFF");
      else if(r == 2) snprintf(val, sizeof val, "%s", st.showFps ? "ON" : "OFF");
      else snprintf(val, sizeof val, "ENTER TO RESET");
    }
    ui.text(rowL + 20.0f, y + 6, label, 1.5f, sel ? 0.96f : 0.68f, sel ? 0.94f : 0.72f, sel ? 0.86f : 0.76f);
    float barW = rowW * 0.26f, barX = rowL + rowW * 0.575f;
    if(slider >= 0.0f){
      ui.quad(barX, y + 8, barW, 12, 0.12f, 0.14f, 0.16f, 1.0f);
      ui.quad(barX, y + 8, barW * clampf(slider, 0.0f, 1.0f), 12, sel ? 0.94f : 0.45f, sel ? 0.65f : 0.50f, sel ? 0.24f : 0.55f, 1.0f);
      ui.text(barX + barW + 20, y + 6, val, 1.5f, sel ? 0.96f : 0.70f, sel ? 0.90f : 0.74f, sel ? 0.70f : 0.78f);
      // the mouse sets the value directly: click the bar, or hold and drag along it
      bool onBar = mouseX >= barX - 6.0f && mouseX <= barX + barW + 6.0f;
      if(hovRow && onBar && (clickNow || p->in.mouse[0])) applySlider(setTab, r, (mouseX - barX) / barW);
    } else {
      ui.text(barX, y + 6, val, 1.5f, sel ? 0.96f : 0.70f, sel ? 0.90f : 0.74f, sel ? 0.70f : 0.78f);
      if(hovRow && clickNow) uiClickRow = r;
    }
  }
  if(menuButton(W * 0.5f, H - 66, 200, 40, "BACK", "", 2)){ st.clampAll(); saveCfg(); state = settingsReturn; }
  ui.textTrackedCentered(W * 0.5f, H - 96, "CLICK A ROW TO CHANGE IT  -  ESC TO GO BACK", 0.9f, 1.4f, 0.42f, 0.40f, 0.38f);
  ui.flush(RW, RH);
}

int gameRun(Platform* p, int argc, char** argv){
  Game g;
  g.init(p);
  std::string shot;
  int frames = 0;
  bool autorun = false, nearKey = false, atVent = false, wantPause = false, lookDown = false, diffScreen = false, nearMon = false;
  bool settingsShot = false, modesShot = false, winShot = false, loseShot = false, verifyPreview = false, verifyStage3 = false;
  bool crouchHold = false, canShot = false, verifyStage4 = false, inVent = false, encounterShot = false, batteryShot = false;
  bool verifyStage5 = false, noteShot = false, mapShot = false, keypadShot = false, aaShot = false;
  uint32_t seedOverride = 0; bool haveSeed = false;
  const char* dumpSteps = nullptr;
  const char* dumpCues = nullptr;
  bool mouseAt = false, clickAt = false; float mousePX = 0, mousePY = 0;
  bool atNoteShot = false, atDoorShot = false, doorOpenShot = false;
  bool verifyInteract = false, verifyMap = false, verifyHunter = false, calmShot = false, mazeStatsShot = false;
  bool click2At = false; float click2PX = 0, click2PY = 0;
  float uiScaleOverride = -1.0f;
  int settingsTab = 0, pauseSelOverride = -1, endSelOverride = -1; float scaleOverride = -1.0f;
  for(int i = 1; i < argc; i++){
    if(!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
    else if(!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--diff") && i + 1 < argc) g.diffSel = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--run")) autorun = true;
    else if(!strcmp(argv[i], "--near-key")) nearKey = true;
    else if(!strcmp(argv[i], "--at-vent")) atVent = true;
    else if(!strcmp(argv[i], "--pause")) wantPause = true;
    else if(!strcmp(argv[i], "--look-down")) lookDown = true;
    else if(!strcmp(argv[i], "--diff-screen")) diffScreen = true;
    else if(!strcmp(argv[i], "--near-monster")) nearMon = true;
    else if(!strcmp(argv[i], "--settings")) settingsShot = true;
    else if(!strcmp(argv[i], "--settings-tab") && i + 1 < argc) settingsTab = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--scale") && i + 1 < argc) scaleOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--ui-scale") && i + 1 < argc) uiScaleOverride = (float)atof(argv[++i]);
    else if(!strcmp(argv[i], "--aa")) aaShot = true;
    else if(!strcmp(argv[i], "--dump-steps") && i + 1 < argc) dumpSteps = argv[++i];
    else if(!strcmp(argv[i], "--dump-cues") && i + 1 < argc) dumpCues = argv[++i];
    else if(!strcmp(argv[i], "--mouse") && i + 2 < argc){ mouseAt = true; mousePX = (float)atof(argv[++i]); mousePY = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--click")) clickAt = true;
    else if(!strcmp(argv[i], "--click2") && i + 2 < argc){ click2At = true; click2PX = (float)atof(argv[++i]); click2PY = (float)atof(argv[++i]); }
    else if(!strcmp(argv[i], "--verify-interact")) verifyInteract = true;
    else if(!strcmp(argv[i], "--verify-map")) verifyMap = true;
    else if(!strcmp(argv[i], "--verify-hunter")) verifyHunter = true;
    else if(!strcmp(argv[i], "--hunter-calm")){ calmShot = true; g_calmShot = true; }
    else if(!strcmp(argv[i], "--maze-stats")) mazeStatsShot = true;
    else if(!strcmp(argv[i], "--tune") && i + 3 < argc){
      BRAID_P = (float)atof(argv[++i]); STUB_P = (float)atof(argv[++i]); SIDE_P = (float)atof(argv[++i]);
    }
    else if(!strcmp(argv[i], "--seed") && i + 1 < argc) seedOverride = (uint32_t)strtoul(argv[++i], nullptr, 10);
    else if(!strcmp(argv[i], "--modes")) modesShot = true;
    else if(!strcmp(argv[i], "--verify-preview")) verifyPreview = true;
    else if(!strcmp(argv[i], "--verify-stage3")) verifyStage3 = true;
    else if(!strcmp(argv[i], "--verify-stage4")) verifyStage4 = true;
    else if(!strcmp(argv[i], "--verify-stage5")) verifyStage5 = true;
    else if(!strcmp(argv[i], "--note")) noteShot = true;
    else if(!strcmp(argv[i], "--at-note")) atNoteShot = true;
    else if(!strcmp(argv[i], "--at-door")) atDoorShot = true;
    else if(!strcmp(argv[i], "--door-open")) doorOpenShot = true;
    else if(!strcmp(argv[i], "--map")) mapShot = true;
    else if(!strcmp(argv[i], "--keypad")) keypadShot = true;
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
  if(aaShot) g.st.aa = 1;
  if(seedOverride){ haveSeed = true; g.runSeed = seedOverride; g.buildWorld(seedOverride); }
  if(dumpSteps){
    bool ok = g.audio.dumpFootsteps(dumpSteps);
    fprintf(stderr, "dump-steps: %s -> %s\n", ok ? "wrote" : "FAILED", dumpSteps);
    return 0;
  }
  if(dumpCues){
    bool ok = g.audio.dumpCues(dumpCues);
    fprintf(stderr, "dump-cues: %s -> %s\n", ok ? "wrote" : "FAILED", dumpCues);
    return 0;
  }
  if(settingsShot){ g.state = 6; g.setTab = settingsTab; g.setRow = 0; g.settingsReturn = 0; }
  if(diffScreen) g.state = 3;
  if(modesShot) g.state = 9;
  if(winShot){ g.state = 4; g.timeSec = 187.0f; g.keysNeeded = DIFFS[g.diffSel].keys; g.keysTaken = g.keysNeeded; g.newBest = true; }
  if(loseShot){ g.state = 5; g.timeSec = 94.0f; }
  if(pauseSelOverride >= 0) g.pauseSel = pauseSelOverride;
  if(endSelOverride >= 0) g.endSel = endSelOverride;
  if(autorun){ if(haveSeed) g.startRun(true); else g.startRun(); }
  if(autorun){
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
    if(lookDown) g.pitch = -0.55f;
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
    if(atDoorShot || doorOpenShot){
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
        fprintf(stderr, "at-door: corridorDist=%.0f\n", bestD);
      }
      g.yaw = std::atan2(-(g.doorX - g.pos.x), -(g.doorZ - g.pos.z));
      g.pitch = -0.04f;
      if(doorOpenShot){ g.doorOpen = true; g.doorAnim = 1.0f; }
    }
    if(noteShot && !g.notes.empty()){ g.noteIdx = 0; g.noteOpen = true; g.codeKnown = true; }
    if(mapShot) g.mapOpen = true;
    if(keypadShot){
      g.keysTaken = g.keysNeeded;
      g.keypadOpen = true; g.keypadBuf = "12";
    }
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
  }
  if(mazeStatsShot){
    int n = 40; double de = 0, ju = 0, cy = 0, mx = 0, av = 0, ce = 0, pl = 0;
    for(int i = 0; i < n; i++){
      Maze mm; generateMaze(mm, 1000u + (uint32_t)i * 7919u);
      MazeStats st = mazeStats(mm);
      de += st.deadEnds; ju += st.junctions; cy += st.cycles; mx += st.maxRun; av += st.avgRun; ce += st.cells; pl += st.plazas;
    }
    fprintf(stderr, "maze-stats: seeds=%d cells=%.0f deadEnds=%.1f junctions=%.1f plazas=%.1f cycles=%.1f maxStraight=%.1f avgStraight=%.2f\n",
            n, ce / n, de / n, ju / n, pl / n, cy / n, mx / n, av / n);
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
    g.hidden = true; g.hideX = g.vents[0].x; g.hideZ = g.vents[0].z;
    g.pos.x = g.hideX; g.pos.z = g.hideZ;
    g.startEncounter();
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
    g.hidden = true; g.hideX = g.vents[0].x; g.hideZ = g.vents[0].z;
    g.pos.x = g.hideX; g.pos.z = g.hideZ;
    g.startEncounter();
    int caughtAt = -1;
    for(int i2 = 0; i2 < steps && g.enc.active; i2++){
      for(int k = 0; k < 512; k++) p->in.down[k] = false;
      g.updateEncounter(0.05f);
      if(g.state == 5){ caughtAt = (int)g.enc.t; break; }
    }
    for(int k = 0; k < 512; k++) p->in.down[k] = false;
    fprintf(stderr, "verify-stage4: vents/batteries per difficulty:");
    for(int di = 0; di < 6; di++)
      fprintf(stderr, " %s=%d/%d(want %d/%d)", DIFFS[di].label, rows[di] / 1000, rows[di] % 1000, DIFFS[di].vents, DIFFS[di].batteries);
    fprintf(stderr, " | heldBreath survived=%.0fs state=%d (1=still playing) | neverHeld caughtAfter=%ds state=%d\n",
            survT, afterGood, caughtAt, g.state);
    return 0;
  }
  for(int k = 0; k < 512; k++) p->in.mousePressed[k % 3] = false;
  if(verifyHunter){
    g.diffSel = 2;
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
    int codeNotes = 0;
    bool textHasCode = false;
    for(auto& n : g.notes){
      if(n.code){ codeNotes++; if(n.text.find(g.exitCode) != std::string::npos) textHasCode = true; }
    }
    // collecting every key must not open the door any more
    g.keysTaken = g.keysNeeded;
    g.updateGame(0.1f);
    bool doorAfterKeys = g.doorOpen;
    // wrong code keeps it shut
    g.keypadBuf = "0000";
    if(g.exitCode == "0000") g.keypadBuf = "1111";
    bool wrong = (g.keypadBuf == g.exitCode);
    g.keypadBuf = g.exitCode;
    bool rightMatches = (g.keypadBuf == g.exitCode);
    fprintf(stderr, "verify-stage5: exitCode=%s notes=%d codeNotes=%d textHasCode=%d doorOpensOnKeysAlone=%d wrongCodeMatches=%d rightCodeMatches=%d\n",
            g.exitCode.c_str(), (int)g.notes.size(), codeNotes, textHasCode ? 1 : 0, doorAfterKeys ? 1 : 0, wrong ? 1 : 0, rightMatches ? 1 : 0);
    return 0;
  }
  if(p->headless() && frames <= 0) frames = 4;
  int frame = 0;
  while(p->alive()){
    p->beginFrame();
    if(mouseAt){ p->in.mx = mousePX; p->in.my = mousePY; }
    if(clickAt && frame == 2) p->in.mousePressed[0] = true;
    if(click2At && frame == 5){ p->in.mx = click2PX; p->in.my = click2PY; p->in.mousePressed[0] = true; }
    if(p->in.pressed[KEY_F11] || (p->in.down[KEY_LALT] && p->in.pressed[KEY_ENTER])){
      p->setFullscreen(!p->fullscreen());
      g.st.full = p->fullscreen();
      g.saveCfg();
      p->in.pressed[KEY_ENTER] = false;
    }
    if(g.state == 0){
      if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.menuSel = (g.menuSel + 1) % 3;
      if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.menuSel = (g.menuSel + 2) % 3;
      if(p->in.pressed[KEY_ENTER]){
        if(g.menuSel == 0){ g.modeSel = 0; g.state = 9; }
        else if(g.menuSel == 1){ g.setTab = 0; g.setRow = 0; g.rebindAction = -1; g.settingsReturn = 0; g.state = 6; }
        else if(!p->headless()) break;
      }
      if(p->in.pressed[KEY_F1]) g.state = 8;
      if(p->in.pressed[KEY_ESC] && !p->headless()) break;
    } else if(g.state == 6){
      g.settingsInput();
    } else if(g.state == 8){
      if(p->in.pressed[KEY_ESC] || p->in.pressed[KEY_ENTER]) g.state = 0;
    } else if(g.state == 9){
      if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D] || p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.modeSel = 1;
      if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A] || p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.modeSel = 0;
      if(p->in.pressed[KEY_ENTER] && g.modeSel == 0) g.buildPreview();
      if(p->in.pressed[KEY_ESC]) g.state = 0;
    } else if(g.state == 3){
      if(p->in.pressed[KEY_RIGHT] || p->in.pressed[KEY_D]) g.diffSel = (g.diffSel + 1) % 6;
      if(p->in.pressed[KEY_LEFT] || p->in.pressed[KEY_A]) g.diffSel = (g.diffSel + 5) % 6;
      if(p->in.pressed[KEY_ENTER]) g.startRun(true);
      if(p->in.pressed[KEY_ESC]) g.state = 9;
    } else if(g.state == 1){
      // the paper map is an overlay, not a pause: TAB folds it out and you keep playing
      if(p->in.pressed[KEY_TAB] && !g.keypadOpen && !g.noteOpen) g.mapOpen = !g.mapOpen;
      if(g.mapOpen && p->in.pressed[KEY_ESC]){ g.mapOpen = false; p->in.pressed[KEY_ESC] = false; }
      if(g.noteOpen || g.keypadOpen){
        if(g.noteOpen && (p->in.pressed[KEY_ESC] || p->in.pressed[KEY_E] || p->in.pressed[KEY_ENTER])) g.noteOpen = false;
        if(g.keypadOpen){
          for(int dk = 0; dk < 10; dk++)
            if(p->in.pressed['0' + dk] && g.keypadBuf.size() < 4) g.keypadBuf.push_back((char)('0' + dk));
          if(p->in.pressed['C']) g.keypadBuf.clear();
          if(p->in.pressed[KEY_ESC]){ g.keypadOpen = false; g.keypadBuf.clear(); }
          if(p->in.pressed[KEY_ENTER]){
            if(g.keypadBuf == g.exitCode){
              g.doorOpen = true; g.keypadOpen = false; g.keypadBuf.clear(); g.audio.door();
              g.toast("CODE ACCEPTED - THE DOOR OPENS");
            } else { g.keypadBuf.clear(); g.audio.lose(); g.toast("WRONG CODE"); }
          }
        }
      } else {
      if(crouchHold) p->in.down[g.st.keys[A_CROUCH]] = true;
      if((inVent || encounterShot) && !g.vents.empty()){
        g.hidden = true; g.hideX = g.vents[0].x; g.hideZ = g.vents[0].z;
        g.pos.x = g.hideX; g.pos.z = g.hideZ; g.eyeY = 1.18f; g.pos.y = 1.18f;
      }
      g.updatePlayer((float)p->dt);
      g.updateGame((float)p->dt);
      if(g.st.pressed(p->in.pressed, p->in.mousePressed, A_PAUSE)) g.state = 2;
      }
    } else if(g.state == 2){
      if(g.st.pressed(p->in.pressed, p->in.mousePressed, A_PAUSE)) g.state = 1;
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
      bool paper = (g.noteOpen || g.keypadOpen);
      p->setCursorVisible(!playing || paper || g.state == 2);
    }
    g.fps = (g.fps > 0.0f) ? (g.fps * 0.90f + (float)(1.0 / std::max(p->dt, 1e-4)) * 0.10f) : (float)(1.0 / std::max(p->dt, 1e-4));
    g.render();
    frame++;
    if(p->headless()){
      if(!shot.empty() && frame == frames) p->screenshot(shot.c_str());
      if(frame >= frames) break;
    }
    p->endFrame();
  }
  g.saveCfg();
  return 0;
}
