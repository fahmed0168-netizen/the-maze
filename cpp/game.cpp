// THE MAZE - native rebuild. Stage A: maze, world, torch lighting, night sky, movement,
// chunked frustum + grid occlusion culling, minimal menu and HUD.
#include "platform.h"
#include "math3d.h"
#include "ui.h"
#include "audio.h"
#include "objmodel.h"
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
       KEY_M=77, KEY_TAB=258, KEY_SPACE=32, KEY_ESC=256, KEY_ENTER=257, KEY_RIGHT=262, KEY_LEFT=263, KEY_DOWN=264, KEY_UP=265, KEY_LSHIFT=340 };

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

static void generateMaze(Maze& m, uint32_t seed){
  Rng rng(seed);
  m.W = MW; m.H = MH;
  m.grid.assign((size_t)m.W * m.H, 1);
  // recursive backtracker on odd cells
  std::vector<int> stack;
  int sx = 1, sz = 1;
  m.grid[m.idx(sx, sz)] = 0;
  stack.push_back(m.idx(sx, sz));
  const int dx[4] = { 2, -2, 0, 0 }, dz[4] = { 0, 0, 2, -2 };
  while(!stack.empty()){
    int cur = stack.back();
    int cx = cur % m.W, cz = cur / m.W;
    int opts[4], n = 0;
    for(int d = 0; d < 4; d++){
      int nx = cx + dx[d], nz = cz + dz[d];
      if(nx > 0 && nz > 0 && nx < m.W - 1 && nz < m.H - 1 && m.grid[m.idx(nx, nz)] == 1) opts[n++] = d;
    }
    if(!n){ stack.pop_back(); continue; }
    int d = opts[rng.range(0, n - 1)];
    int nx = cx + dx[d], nz = cz + dz[d];
    m.grid[m.idx((cx + nx) / 2, (cz + nz) / 2)] = 0;
    m.grid[m.idx(nx, nz)] = 0;
    stack.push_back(m.idx(nx, nz));
  }
  // braid: knock out extra walls so the maze has loops and rooms
  for(int z = 1; z < m.H - 1; z++)
    for(int x = 1; x < m.W - 1; x++){
      if(m.grid[m.idx(x, z)] != 1) continue;
      int floors = 0;
      if(!m.isWall(x - 1, z)) floors++;
      if(!m.isWall(x + 1, z)) floors++;
      if(!m.isWall(x, z - 1)) floors++;
      if(!m.isWall(x, z + 1)) floors++;
      if(floors >= 3 && rng.next() < 0.55f) m.grid[m.idx(x, z)] = 0;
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
  "out vec3 vWorld; out vec3 vNrm; out vec2 vUV;\n"
  "void main(){ vWorld=aPos; vNrm=aNrm; vUV=aUV; gl_Position=uVP*vec4(aPos,1.0); }\n";
static const char* WORLD_FS =
  "#version 330 core\n"
  "in vec3 vWorld; in vec3 vNrm; in vec2 vUV;\n"
  "uniform sampler2D uTex;\n"
  "uniform vec3 uCam, uTorchPos, uTorchDir, uMoonDir, uFogColor;\n"
  "uniform float uTorchOn, uTorchRange, uFogNear, uFogFar, uAmbient, uTint;\n"
  "uniform vec3 uTintCol;\n"
  "uniform float uBright;\n"
  "out vec4 FragColor;\n"
  "void main(){\n"
  "  vec3 N=normalize(vNrm);\n"
  "  vec3 base=texture(uTex,vUV).rgb*uTint*uTintCol;\n"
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
  "uniform mat4 uVP; uniform mat4 uModel;\n"
  "out vec3 vWorld; out vec3 vNrm; out vec2 vUV;\n"
  "void main(){ vec4 w=uModel*vec4(aPos,1.0); vWorld=w.xyz; vNrm=mat3(uModel)*aNrm; vUV=aUV; gl_Position=uVP*w; }\n";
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
  const char* label; int keys; int monsters; float patrol, chase, vision, hear;
};
static const Diff DIFFS[6] = {
  { "PRACTICE",  8, 0, 1.7f, 2.9f,  0.0f, 0.55f },
  { "EASY",      8, 1, 1.7f, 2.9f,  9.0f, 0.70f },
  { "NORMAL",   12, 1, 2.1f, 3.7f, 12.0f, 1.00f },
  { "HARD",     18, 1, 2.5f, 4.6f, 15.0f, 1.45f },
  { "NIGHTMARE",18, 2, 2.5f, 4.6f, 15.0f, 1.45f },
  { "HELL",     24, 2, 2.9f, 6.4f, 18.0f, 1.80f },
};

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
};

struct Game {
  Platform* p = nullptr;
  UiBatch ui;
  GLuint worldProg = 0, skyProg = 0, skyVao = 0, propProg = 0, cubeVao = 0;
  GLuint floorTex = 0, wallTex = 0, metalTex = 0;
  GLuint floorVao = 0, floorVbo = 0;
  std::vector<Chunk> chunks;
  Maze maze;
  Frustum frustum;

  Vec3 pos{0, 1.62f, 0};
  float yaw = 0, pitch = 0;
  float stamina = 1.0f, battery = 1.0f;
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
  Settings st;
  std::string cfgPath;
  float fps = 0.0f, bobT = 0.0f, bobOff = 0.0f;
  int setTab = 0, setRow = 0, rebindAction = -1, settingsReturn = 0;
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
  void ensureSceneTarget(int w, int h);
  void settingsInput();
  void saveCfg();
  void drawSettings();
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
  const float speed = 3.1f, sprint = 5.0f;
  bool dFwd = st.down(p->in.down, p->in.mouse, A_FWD), dBack = st.down(p->in.down, p->in.mouse, A_BACK);
  bool dLeft = st.down(p->in.down, p->in.mouse, A_LEFT), dRight = st.down(p->in.down, p->in.mouse, A_RIGHT);
  float fw = (dFwd ? 1.0f : 0.0f) - (dBack ? 1.0f : 0.0f);
  float strafe = (dRight ? 1.0f : 0.0f) - (dLeft ? 1.0f : 0.0f);
  // lean: peek keys slide and roll the camera a little
  float leanIn = (st.down(p->in.down, p->in.mouse, A_PEEK_R) ? 1.0f : 0.0f)
               - (st.down(p->in.down, p->in.mouse, A_PEEK_L) ? 1.0f : 0.0f);
  lean += (leanIn - lean) * clampf(dt * 9.0f, 0.0f, 1.0f);
  if(hidden){ fw = 0.0f; strafe = 0.0f; }
  bool wantSprint = st.down(p->in.down, p->in.mouse, A_RUN) && stamina > 0.02f && fw > 0.0f;
  float sp = wantSprint ? sprint : speed;
  stamina = clampf(stamina + (wantSprint ? -0.22f : 0.14f) * dt, 0.0f, 1.0f);
  float sy = std::sin(yaw), cy = std::cos(yaw);
  float vx = (-sy * fw + cy * strafe) * sp * dt;
  float vz = (-cy * fw - sy * strafe) * sp * dt;
  // axis-separated collision against the grid
  if(!solidAt(pos.x + vx + (vx > 0 ? PLAYER_R : -PLAYER_R), pos.z)) pos.x += vx;
  if(!solidAt(pos.x, pos.z + vz + (vz > 0 ? PLAYER_R : -PLAYER_R))) pos.z += vz;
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
    if(stepT <= 0.0f){ stepT = wantSprint ? 0.31f : 0.46f; audio.footstep(); }
  } else stepT = 0.0f;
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
  if(st.pressed(p->in.pressed, p->in.mousePressed, A_INTERACT) && nearVent) hidden = !hidden;
  battery = clampf(battery + (torchOn ? -0.006f : 0.002f) * dt, 0.0f, 1.0f);
  if(battery <= 0.0f) torchOn = false;
  timeSec += dt;
  updateVisibility();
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

Mat4 Game::modelFor(float x, float y, float z, float sx, float sy, float sz){
  Mat4 m;
  m.m[0] = sx; m.m[5] = sy; m.m[10] = sz;
  m.m[12] = x; m.m[13] = y; m.m[14] = z;
  return m;
}

void Game::updateGame(float dt){
  const Diff& d = DIFFS[diffSel];
  // key pickup
  for(auto& k : keys){
    if(k.taken) continue;
    float dx = k.x - pos.x, dz = k.z - pos.z;
    if(dx * dx + dz * dz < 1.5f * 1.5f){ k.taken = true; keysTaken++; audio.key(); }
  }
  if(keysTaken >= keysNeeded && !doorOpen){ doorOpen = true; audio.door(); }

  // monsters: chase when they can see the player, otherwise patrol toward a wandering target
  int pcx = (int)(pos.x / CELL), pcz = (int)(pos.z / CELL);
  for(auto& mn : monsters){
    int mcx = (int)(mn.x / CELL), mcz = (int)(mn.z / CELL);
    float dx = pos.x - mn.x, dz = pos.z - mn.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    bool sees = !hidden && dist < d.vision && losClear(maze, mcx, mcz, pcx, pcz);
    if(sees){ mn.state = 1; mn.lastSeenX = pos.x; mn.lastSeenZ = pos.z; mn.searchT = 6.0f; }
    else if(mn.state == 1){ mn.state = 2; }
    if(mn.state == 2){ mn.searchT -= dt; if(mn.searchT <= 0) mn.state = 0; }

    mn.animT += dt;
    mn.repathT -= dt;
    if(mn.repathT <= 0 || mn.pathI >= (int)mn.path.size()){
      mn.repathT = 0.45f;
      int tx = pcx, tz = pcz;
      if(mn.state == 0){
        // patrol: pick a key cell or the exit as a destination
        if(!keys.empty()){
          int pick = (int)((mn.x + mn.z) * 7.0f) % (int)keys.size();
          tx = (int)(keys[pick].x / CELL); tz = (int)(keys[pick].z / CELL);
        }
      } else if(mn.state == 2){
        tx = (int)(mn.lastSeenX / CELL); tz = (int)(mn.lastSeenZ / CELL);
      }
      bfsPath(maze, mcx, mcz, tx, tz, mn.path);
      mn.pathI = 0;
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
    if(dist < 1.15f && !hidden){ state = 5; endSel = 0; audio.lose(); }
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
  // keys: a small gold block plus a floating marker above it
  for(auto& k : keys){
    if(k.taken) continue;
    bool vis = visible[maze.idx((int)(k.x / CELL), (int)(k.z / CELL))];
    if(!vis) continue;
    Mat4 m = modelFor(k.x, 0.55f, k.z, 0.26f, 0.26f, 0.26f);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 2.6f);
    glUniform3f(uTintCol, 1.0f, 0.78f, 0.30f);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
  }
  // exit door
  {
    bool vis = visible[maze.idx(maze.exitX, maze.exitZ)];
    if(vis){
      glBindTexture(GL_TEXTURE_2D, metalTex);
      Mat4 m = modelFor(doorX, WALL_H * 0.5f, doorZ, 2.4f, WALL_H, 0.35f);
      glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), doorOpen ? 0.9f : 1.4f);
      glUniform3f(uTintCol, doorOpen ? 0.55f : 1.0f, doorOpen ? 0.85f : 0.62f, doorOpen ? 0.65f : 0.28f);
      glDrawArrays(GL_TRIANGLES, 0, 36);
      glUniform3f(uTintCol, 1.0f, 1.0f, 1.0f);
      glUniform1f(glGetUniformLocation(propProg, "uTint"), 1.0f);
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
    if(om.ok){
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
  // vents: a dark grate on the floor
  for(auto& v : vents){
    bool vis = visible[maze.idx((int)(v.x / CELL), (int)(v.z / CELL))];
    if(!vis) continue;
    glBindTexture(GL_TEXTURE_2D, metalTex);
    Mat4 m = modelFor(v.x, 0.055f, v.z, 1.7f, 0.11f, 1.7f);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, m.m);
    glUniform1f(glGetUniformLocation(propProg, "uTint"), 0.30f);
    glDrawArrays(GL_TRIANGLES, 0, 36);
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

void Game::render(){
  Vec3 fwd(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
  Vec3 right(std::cos(yaw), 0, -std::sin(yaw));
  Vec3 up0 = cross(right, fwd);
  Vec3 eye = pos + right * (lean * 0.62f);
  eye.y += bobOff;
  float roll = -lean * 0.10f;
  Vec3 up = up0 * std::cos(roll) + right * std::sin(roll);
  Mat4 view = Mat4::lookAt(eye, eye + fwd, up);
  int rw = (int)((float)p->width * st.scale); if(rw < 320) rw = 320;
  int rh = (int)((float)p->height * st.scale); if(rh < 180) rh = 180;
  ensureSceneTarget(rw, rh);
  Mat4 proj = Mat4::perspective(st.fov, (float)rw / (float)rh, 0.06f, st.fogFar + 8.0f);
  Mat4 vp = proj * view;
  frustum.fromMatrix(vp);

  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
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

  // upscale the scaled render target to the window, then draw the HUD at full resolution
  glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->targetFbo());
  glBlitFramebuffer(0, 0, rw, rh, 0, 0, p->width, p->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, p->targetFbo());
  glViewport(0, 0, p->width, p->height);

  drawHud();
}

void Game::drawHud(){
  int W = p->width, H = p->height;
  char buf[160];
  if(state == 0){
    ui.quad(0, 0, (float)W, (float)H, 0.012f, 0.016f, 0.022f, 0.86f);
    ui.textCentered(W * 0.5f, H * 0.21f, "THE MAZE", 8.0f, 0.92f, 0.94f, 0.96f);
    ui.textCentered(W * 0.5f, H * 0.365f, "FIND THE KEYS - OPEN THE DOOR - DO NOT BE CAUGHT", 1.3f, 0.42f, 0.47f, 0.52f);
    const char* items[4] = { "PLAY", "SETTINGS", "CONTROLS", "QUIT" };
    for(int i = 0; i < 4; i++){
      float y = H * 0.44f + i * 64.0f;
      bool sel = (menuSel == i);
      ui.quad(W * 0.5f - 170, y, 340, 50, sel ? 0.20f : 0.09f, sel ? 0.15f : 0.10f, sel ? 0.06f : 0.11f, 0.95f);
      ui.frame(W * 0.5f - 170, y, 340, 50, 2, sel ? 0.94f : 0.22f, sel ? 0.65f : 0.25f, sel ? 0.24f : 0.27f);
      ui.textCentered(W * 0.5f, y + 18, items[i], 2.0f, sel ? 0.96f : 0.60f, sel ? 0.78f : 0.64f, sel ? 0.45f : 0.68f);
    }
    // best time per difficulty, as the web build shows on the menu
    {
      float bx = W - 300.0f, by = H * 0.44f;
      ui.quad(bx - 16, by - 34, 268, 34 + 6 * 26, 0.05f, 0.06f, 0.07f, 0.80f);
      ui.frame(bx - 16, by - 34, 268, 34 + 6 * 26, 2, 0.20f, 0.24f, 0.28f);
      ui.text(bx, by - 22, "BEST TIMES", 1.5f, 0.70f, 0.74f, 0.78f);
      for(int i = 0; i < 6; i++){
        float y = by + i * 26.0f;
        ui.text(bx, y, DIFFS[i].label, 1.3f, 0.60f, 0.64f, 0.68f);
        char tb[32];
        if(st.bestSet[i]) snprintf(tb, sizeof tb, "%02d:%02d", (int)st.best[i] / 60, (int)st.best[i] % 60);
        else snprintf(tb, sizeof tb, "--:--");
        ui.text(bx + 170, y, tb, 1.3f, st.bestSet[i] ? 0.92f : 0.40f, st.bestSet[i] ? 0.78f : 0.42f, st.bestSet[i] ? 0.42f : 0.46f);
      }
    }
    ui.text(W - 250, H - 24, "THE MAZE - v3.1.3-cpp", 1.2f, 0.30f, 0.33f, 0.36f);
  } else if(state == 9){
    ui.quad(0, 0, (float)W, (float)H, 0.012f, 0.016f, 0.022f, 0.90f);
    ui.textCentered(W * 0.5f, 54, "SELECT MODE", 2.4f, 0.86f, 0.89f, 0.93f);
    float cw = 360, ch = 236, gap = 28;
    float x0 = (W - (2 * cw + gap)) * 0.5f, cy = (H - ch) * 0.5f - 26.0f;
    for(int i = 0; i < 2; i++){
      float x = x0 + i * (cw + gap);
      bool sel = (modeSel == i), locked = (i == 1);
      ui.quad(x, cy, cw, ch, sel ? 0.15f : 0.06f, sel ? 0.12f : 0.07f, sel ? 0.06f : 0.08f, 0.96f);
      ui.frame(x, cy, cw, ch, 2, sel ? 0.94f : 0.18f, sel ? 0.65f : 0.21f, sel ? 0.24f : 0.24f);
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
    ui.textCentered(W * 0.5f, H - 74, "LEFT / RIGHT TO CHOOSE - ENTER TO PLAY", 1.35f, 0.50f, 0.55f, 0.60f);
    ui.textCentered(W * 0.5f, H - 44, "ESC - BACK", 1.4f, 0.55f, 0.60f, 0.66f);
  } else if(state == 3){
    ui.quad(0, 0, (float)W, (float)H, 0.012f, 0.016f, 0.022f, 0.90f);
    ui.textCentered(W * 0.5f, 26, "SELECT DIFFICULTY", 2.2f, 0.85f, 0.88f, 0.92f);
    const Diff& d = DIFFS[diffSel];
    snprintf(buf, sizeof buf, "%d KEYS   %d HUNTER%s", d.keys, d.monsters, d.monsters == 1 ? "" : "S");
    ui.textCentered(W * 0.5f, 58, buf, 1.4f, 0.55f, 0.60f, 0.66f);
    float cw = 170, gap = 12, total = 6 * cw + 5 * gap;
    float x0 = (W - total) * 0.5f;
    for(int i = 0; i < 6; i++){
      float x = x0 + i * (cw + gap), y = 96;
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
    ui.textCentered(W * 0.5f, H - 98, "LEFT / RIGHT TO CHOOSE", 1.4f, 0.50f, 0.55f, 0.60f);
    ui.quad(W * 0.5f - 150, H - 62, 300, 44, 0.20f, 0.15f, 0.06f, 0.95f);
    ui.frame(W * 0.5f - 150, H - 62, 300, 44, 2, 0.94f, 0.65f, 0.24f);
    ui.textCentered(W * 0.5f, H - 48, "ENTER THE MAZE", 1.7f, 0.96f, 0.78f, 0.45f);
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
    ui.textCentered(W * 0.5f, H - 60, "ESC - BACK", 1.5f, 0.55f, 0.60f, 0.66f);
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
    if(nearVent){
      ui.quad(W * 0.5f - 200, H * 0.5f + 34, 400, 30, 0.05f, 0.06f, 0.07f, 0.78f);
      ui.textCentered(W * 0.5f, H * 0.5f + 43, hidden ? "SPACE - LEAVE THE VENT" : "SPACE - HIDE IN THE VENT", 1.4f, 0.90f, 0.85f, 0.60f);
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
      ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.03f, 0.04f, 0.80f);
      ui.textCentered(W * 0.5f, H * 0.22f, "PAUSED", 4.0f, 0.92f, 0.94f, 0.96f);
      const char* pitems[4] = { "RESUME", "SETTINGS", "RESTART", "MAIN MENU" };
      for(int i = 0; i < 4; i++){
        float y = H * 0.36f + i * 62.0f;
        bool sel = (pauseSel == i);
        ui.quad(W * 0.5f - 170, y, 340, 50, sel ? 0.20f : 0.09f, sel ? 0.15f : 0.10f, sel ? 0.06f : 0.11f, 0.95f);
        ui.frame(W * 0.5f - 170, y, 340, 50, 2, sel ? 0.94f : 0.22f, sel ? 0.65f : 0.25f, sel ? 0.24f : 0.27f);
        ui.textCentered(W * 0.5f, y + 18, pitems[i], 2.0f, sel ? 0.96f : 0.60f, sel ? 0.78f : 0.64f, sel ? 0.45f : 0.68f);
      }
      ui.textCentered(W * 0.5f, H - 44, "UP / DOWN - ENTER", 1.3f, 0.45f, 0.50f, 0.55f);
    }
  } else {
    ui.quad(0, 0, (float)W, (float)H, 0.02f, 0.03f, 0.04f, 0.86f);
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
      float y = H * 0.55f + i * 62.0f;
      bool sel = (endSel == i);
      ui.quad(W * 0.5f - 170, y, 340, 50, sel ? 0.20f : 0.09f, sel ? 0.15f : 0.10f, sel ? 0.06f : 0.11f, 0.95f);
      ui.frame(W * 0.5f - 170, y, 340, 50, 2, sel ? 0.94f : 0.22f, sel ? 0.65f : 0.25f, sel ? 0.24f : 0.27f);
      ui.textCentered(W * 0.5f, y + 18, eitems[i], 2.0f, sel ? 0.96f : 0.60f, sel ? 0.78f : 0.64f, sel ? 0.45f : 0.68f);
    }
  }
  ui.flush(W, H);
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
  for(int z = 1; z < maze.H - 1 && (int)vents.size() < 10; z++)
    for(int x = 1; x < maze.W - 1 && (int)vents.size() < 10; x++){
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
      if((int)vents.size() >= 8) break;
      vents.push_back(Vent{ (x + 0.5f) * CELL, (z + 0.5f) * CELL });
    }
  lean = 0;
  hidden = false;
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
  objLoad(g_assetRoot + "assets/models/skeleton.obj", monMesh[0]);
  objLoad(g_assetRoot + "assets/models/bat.obj", monMesh[1]);
  objLoad(g_assetRoot + "assets/models/slime.obj", monMesh[2]);
  usedAssets = (g_assetRoot.size() > 0);
  if(!getenv("MAZE_NO_AUDIO")) audio.init((g_assetRoot + "assets/audio").c_str());
  cfgPath = g_assetRoot + "settings.cfg";
  if(!p->headless()) st.load(cfgPath);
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
    case 0: return 6;   // preset, scale, distance, fov, brightness, reset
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

  if(setTab == 0){
    if(setRow == 0 && dir){ st.applyPreset(st.preset + dir); saveCfg(); }
    else if(setRow == 1 && dir){ st.scale = clampf(st.scale + dir * 0.05f, 0.40f, 1.0f); saveCfg(); }
    else if(setRow == 2 && dir){ st.fogFar = clampf(st.fogFar + dir * 2.0f, 16.0f, 60.0f); saveCfg(); }
    else if(setRow == 3 && dir){ st.fov = clampf(st.fov + dir * 1.0f, 60.0f, 100.0f); saveCfg(); }
    else if(setRow == 4 && dir){ st.brightness = clampf(st.brightness + dir * 0.05f, 0.50f, 1.80f); saveCfg(); }
    else if(setRow == 5 && enter){ st.defaults(); audio.setVolumes(st.volume, st.sfxVol, st.monVol); saveCfg(); }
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
  int W = p->width, H = p->height;
  char buf[160], kb[32];
  ui.quad(0, 0, (float)W, (float)H, 0.012f, 0.016f, 0.022f, 0.96f);
  ui.textCentered(W * 0.5f, 22, "SETTINGS", 2.6f, 0.92f, 0.94f, 0.96f);
  snprintf(buf, sizeof buf, "%d FPS", (int)(fps + 0.5f));
  ui.text(W - 160, 30, buf, 1.4f, 0.55f, 0.70f, 0.50f);

  const char* tabs[4] = { "GRAPHICS", "AUDIO", "CONTROLS", "GAMEPLAY" };
  float tw = 190, gap = 10, total = 4 * tw + 3 * gap, tx0 = (W - total) * 0.5f;
  for(int i = 0; i < 4; i++){
    float x = tx0 + i * (tw + gap);
    bool on = (setTab == i);
    ui.quad(x, 62, tw, 40, on ? 0.20f : 0.07f, on ? 0.15f : 0.08f, on ? 0.06f : 0.10f, 0.95f);
    ui.frame(x, 62, tw, 40, 2, on ? 0.94f : 0.20f, on ? 0.65f : 0.24f, on ? 0.24f : 0.27f);
    ui.textCentered(x + tw * 0.5f, 74, tabs[i], 1.5f, on ? 0.96f : 0.62f, on ? 0.80f : 0.66f, on ? 0.48f : 0.70f);
  }

  int rows = tabRows(setTab);
  float rh = std::min(42.0f, (H - 210.0f) / (float)rows);
  float y0 = 122.0f;
  for(int r = 0; r < rows; r++){
    float y = y0 + r * rh;
    bool sel = (r == setRow);
    if(sel) ui.quad(W * 0.5f - 460, y - 6, 920, rh - 4, 0.10f, 0.12f, 0.10f, 0.85f);
    const char* label = "";
    char val[96] = "";
    float slider = -1.0f;   // 0..1 when the row is a slider
    if(setTab == 0){
      const char* lb[6] = { "QUALITY PRESET", "RENDER SCALE", "VIEW DISTANCE", "FIELD OF VIEW", "BRIGHTNESS", "RESET DEFAULTS" };
      label = lb[r];
      if(r == 0) snprintf(val, sizeof val, "%s", PRESET_NAMES[st.preset]);
      else if(r == 1){ snprintf(val, sizeof val, "%d%%", (int)(st.scale * 100 + 0.5f)); slider = (st.scale - 0.40f) / 0.60f; }
      else if(r == 2){ snprintf(val, sizeof val, "%d m", (int)(st.fogFar + 0.5f)); slider = (st.fogFar - 16.0f) / 44.0f; }
      else if(r == 3){ snprintf(val, sizeof val, "%d deg", (int)(st.fov + 0.5f)); slider = (st.fov - 60.0f) / 40.0f; }
      else if(r == 4){ snprintf(val, sizeof val, "%d%%", (int)(st.brightness * 100 + 0.5f)); slider = (st.brightness - 0.50f) / 1.30f; }
      else snprintf(val, sizeof val, "ENTER TO RESET");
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
    ui.text(W * 0.5f - 440, y + 6, label, 1.5f, sel ? 0.96f : 0.68f, sel ? 0.94f : 0.72f, sel ? 0.86f : 0.76f);
    if(slider >= 0.0f){
      float bx = W * 0.5f + 60, bw = 240;
      ui.quad(bx, y + 8, bw, 12, 0.12f, 0.14f, 0.16f, 1.0f);
      ui.quad(bx, y + 8, bw * clampf(slider, 0.0f, 1.0f), 12, sel ? 0.94f : 0.45f, sel ? 0.65f : 0.50f, sel ? 0.24f : 0.55f, 1.0f);
      ui.text(bx + bw + 20, y + 6, val, 1.5f, sel ? 0.96f : 0.70f, sel ? 0.90f : 0.74f, sel ? 0.70f : 0.78f);
    } else {
      ui.text(W * 0.5f + 60, y + 6, val, 1.5f, sel ? 0.96f : 0.70f, sel ? 0.90f : 0.74f, sel ? 0.70f : 0.78f);
    }
  }
  ui.textCentered(W * 0.5f, H - 74, "UP / DOWN ROW    LEFT / RIGHT CHANGE    TAB NEXT TAB    ENTER SELECT", 1.3f, 0.50f, 0.55f, 0.60f);
  ui.textCentered(W * 0.5f, H - 46, "ESC - BACK", 1.4f, 0.62f, 0.66f, 0.70f);
  ui.flush(W, H);
}

int gameRun(Platform* p, int argc, char** argv){
  Game g;
  g.init(p);
  std::string shot;
  int frames = 0;
  bool autorun = false, nearKey = false, atVent = false, wantPause = false, lookDown = false, diffScreen = false, nearMon = false;
  bool settingsShot = false, modesShot = false, winShot = false, loseShot = false, verifyPreview = false;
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
    else if(!strcmp(argv[i], "--modes")) modesShot = true;
    else if(!strcmp(argv[i], "--verify-preview")) verifyPreview = true;
    else if(!strcmp(argv[i], "--win")) winShot = true;
    else if(!strcmp(argv[i], "--lose")) loseShot = true;
    else if(!strcmp(argv[i], "--pause-sel") && i + 1 < argc) pauseSelOverride = atoi(argv[++i]);
    else if(!strcmp(argv[i], "--end-sel") && i + 1 < argc) endSelOverride = atoi(argv[++i]);
  }
  if(scaleOverride > 0.0f) g.st.scale = scaleOverride;
  if(settingsShot){ g.state = 6; g.setTab = settingsTab; g.setRow = 0; g.settingsReturn = 0; }
  if(diffScreen) g.state = 3;
  if(modesShot) g.state = 9;
  if(winShot){ g.state = 4; g.timeSec = 187.0f; g.keysNeeded = DIFFS[g.diffSel].keys; g.keysTaken = g.keysNeeded; g.newBest = true; }
  if(loseShot){ g.state = 5; g.timeSec = 94.0f; }
  if(pauseSelOverride >= 0) g.pauseSel = pauseSelOverride;
  if(endSelOverride >= 0) g.endSel = endSelOverride;
  if(autorun) g.startRun();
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
            if(d < 4.0f) continue;                 // stand a few cells back so the key is in view
            float score = std::fabs(d - 9.0f);
            if(score < bestD){ bestD = score; g.pos = Vec3((x + 0.5f) * CELL, 1.62f, (z + 0.5f) * CELL); }
          }
      g.yaw = std::atan2(-(k.x - g.pos.x), -(k.z - g.pos.z));
      g.pitch = -0.18f;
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
          g.pitch = -0.42f;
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
    if(wantPause) g.state = 2;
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
  if(p->headless() && frames <= 0) frames = 4;
  int frame = 0;
  while(p->alive()){
    p->beginFrame();
    if(g.state == 0){
      if(p->in.pressed[KEY_DOWN] || p->in.pressed[KEY_S]) g.menuSel = (g.menuSel + 1) % 4;
      if(p->in.pressed[KEY_UP] || p->in.pressed[KEY_W]) g.menuSel = (g.menuSel + 3) % 4;
      if(p->in.pressed[KEY_ENTER]){
        if(g.menuSel == 0){ g.modeSel = 0; g.state = 9; }
        else if(g.menuSel == 1){ g.setTab = 0; g.setRow = 0; g.rebindAction = -1; g.settingsReturn = 0; g.state = 6; }
        else if(g.menuSel == 2) g.state = 8;
        else if(g.menuSel == 3 && !p->headless()) break;
      }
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
      g.updatePlayer((float)p->dt);
      g.updateGame((float)p->dt);
      if(g.st.pressed(p->in.pressed, p->in.mousePressed, A_PAUSE)) g.state = 2;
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
