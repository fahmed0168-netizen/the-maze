// MAZEBOUND - the intro cutscene player.
//
// The cutscene is a folder of JPEG frames plus one WAV, exported by the video task:
//   assets/cutscene/frames/frame_0001.jpg ... frame_0480.jpg   640x360, 24 fps, 20.000 s
//   assets/cutscene/audio/intro.wav                            PCM 16-bit mono 44100 Hz, 20.000 s
// It streams from disk: a worker thread decodes frames ahead into a ring buffer and the main
// thread uploads one texture per frame, so nothing is decoded on the frame it is drawn. The WAV
// clock drives the frame index, so the picture cannot drift from the sound; if there is no audio
// device the wall clock drives it instead and it still plays. Any key, any mouse button or ESC
// skips straight to the maze.
#pragma once
#include <vector>
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <chrono>
#include "stb_image.h"
#include "audio.h"

struct CutscenePlayer {
  // ---- what the export is; read from assets/cutscene/intro.txt when that file exists
  std::string root, framesDir, audioPath;
  int frameCount = 0, fw = 0, fh = 0;
  float fps = 24.0f;
  bool ready = false;
  std::string why = "not opened";

  // ---- frame ring, decoded on the worker thread
  static const int RING = 12;
  struct Slot { std::vector<unsigned char> px; int idx = -1; bool filled = false; };
  Slot ring[RING];
  std::mutex mu;
  std::condition_variable cvWork, cvDone;
  std::thread worker;
  std::atomic<bool> quit{false};
  int nextDecode = 0;         // 0-based frame the worker will decode next
  int taken = 0;              // 0-based frame the main thread will upload next

  // ---- GL
  GLuint tex[RING] = {0};
  GLuint prog = 0, vao = 0, vbo = 0;
  int uploadedFor = -1;       // the frame currently in the slot it was uploaded to
  GLuint uploadedTex = 0;

  // ---- play state
  bool started = false, done = false;
  float wallT = 0.0f;         // fallback clock when there is no audio
  float lastAudioT = -1.0f;   // the audio playhead as last seen, and how long it has been still
  float audioStallT = 0.0f;
  bool audioLive = false;
  float pinTime = -1.0f;      // capture hook: hold the cutscene at this time
  int lastIndex = -1;

  // ---- measurements for the report
  double decodeMsSum = 0.0;
  int decodeN = 0;
  float decodeMsMax = 0.0f;
  int starved = 0, shown = 0, skipped = 0;
  double uploadMsSum = 0.0; int uploadN = 0; float uploadMsMax = 0.0f;
  float shownFrom = -1.0f, shownTo = -1.0f;

  Audio* audio = nullptr;
  void setAudio(Audio* a){ audio = a; }

  ~CutscenePlayer(){ close(); }

  // Reads the export layout. Returns false and leaves why set when the files are not there, so
  // the caller can go straight into the maze instead of showing a black screen.
  bool open(const std::string& assetRoot){
    root = assetRoot + "cutscene/";
    framesDir = root + "frames/";
    audioPath = root + "audio/intro.wav";
    frameCount = 480; fw = 640; fh = 360; fps = 24.0f;
    // optional manifest, so a re-export at another size or rate does not need a rebuild
    FILE* m = fopen((root + "intro.txt").c_str(), "rb");
    if(m){
      char line[256];
      while(fgets(line, sizeof line, m)){
        char k[64] = ""; char v[192] = "";
        if(sscanf(line, "%63[^= ] = %191[^\n]", k, v) != 2) continue;
        if(!strcmp(k, "frames")) frameCount = atoi(v);
        else if(!strcmp(k, "width")) fw = atoi(v);
        else if(!strcmp(k, "height")) fh = atoi(v);
        else if(!strcmp(k, "fps")) fps = (float)atof(v);
        else if(!strcmp(k, "audio")) audioPath = root + v;
      }
      fclose(m);
    }
    if(frameCount <= 0 || fw <= 0 || fh <= 0 || fps <= 0.0f){ why = "manifest has no usable frame count, size or rate"; return false; }
    char first[512];
    snprintf(first, sizeof first, "%sframe_%04d.jpg", framesDir.c_str(), 1);
    FILE* f = fopen(first, "rb");
    if(!f){ why = std::string("frame 1 is missing: ") + first; return false; }
    fclose(f);
    char last[512];
    snprintf(last, sizeof last, "%sframe_%04d.jpg", framesDir.c_str(), frameCount);
    f = fopen(last, "rb");
    if(!f){ why = std::string("the last frame is missing: ") + last; return false; }
    fclose(f);
    for(int i = 0; i < RING; i++) ring[i].px.resize((size_t)fw * fh * 4);
    if(!prog) buildGl();
    ready = true;
    why = "ok";
    return ready;
  }

  bool buildGl(){
    static const char* VS =
      "#version 330 core\n"
      "layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV;\n"
      "out vec2 vUV;\n"
      "void main(){ vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    static const char* FS =
      "#version 330 core\n"
      "in vec2 vUV; out vec4 o; uniform sampler2D uTex;\n"
      "void main(){ o = vec4(texture(uTex, vUV).rgb, 1.0); }\n";
    prog = uiLink(VS, FS);
    if(!prog){ why = "the cutscene shader did not build"; return false; }
    if(!vao) glGenVertexArrays(1, &vao);
    if(!vbo) glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(6 * 4 * sizeof(float)), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glBindVertexArray(0);
    for(int i = 0; i < RING; i++){
      if(!tex[i]) glGenTextures(1, &tex[i]);
      glBindTexture(GL_TEXTURE_2D, tex[i]);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return true;
  }

  // ---- the decode worker: fills slots in order, waits when the ring is full
  void workerLoop(){
    while(!quit.load()){
      int idx = nextDecode;
      if(idx >= frameCount) break;
      int slot = idx % RING;
      {
        std::unique_lock<std::mutex> lk(mu);
        cvWork.wait(lk, [&]{ return quit.load() || !ring[slot].filled; });
        if(quit.load()) break;
      }
      char path[512];
      snprintf(path, sizeof path, "%sframe_%04d.jpg", framesDir.c_str(), idx + 1);
      int w = 0, h = 0, n = 0;
      auto t0 = std::chrono::steady_clock::now();
      unsigned char* px = stbi_load(path, &w, &h, &n, 4);
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if(!px || w != fw || h != fh){
        if(px) stbi_image_free(px);
        fprintf(stderr, "cutscene: frame %d did not decode (%dx%d, wanted %dx%d)\n", idx + 1, w, h, fw, fh);
        why = "a frame did not decode";
        break;
      }
      {
        std::lock_guard<std::mutex> lk(mu);
        memcpy(ring[slot].px.data(), px, (size_t)fw * fh * 4);
        ring[slot].idx = idx;
        ring[slot].filled = true;
        decodeMsSum += ms; decodeN++;
        if((float)ms > decodeMsMax) decodeMsMax = (float)ms;
      }
      stbi_image_free(px);
      nextDecode++;
      cvDone.notify_all();
    }
  }

  void start(){
    if(!ready || started) return;
    started = true; done = false;
    wallT = 0.0f; lastIndex = -1; uploadedFor = -1; uploadedTex = 0;
    lastAudioT = -1.0f; audioStallT = 0.0f; audioLive = false;
    nextDecode = 0; taken = 0;
    for(int i = 0; i < RING; i++){ ring[i].filled = false; ring[i].idx = -1; }
    quit.store(false);
    if(audio && audio->movieLoad(audioPath.c_str())) audio->moviePlay();
    worker = std::thread([this]{ workerLoop(); });
  }

  void close(){
    quit.store(true);
    cvWork.notify_all();
    if(worker.joinable()) worker.join();
    for(int i = 0; i < RING; i++){ if(tex[i]){ glDeleteTextures(1, &tex[i]); tex[i] = 0; } }
    if(audio) audio->movieStop();
    started = false;
  }

  void skip(){ if(started && !done){ done = true; skipped++; if(audio) audio->movieStop(); } }

  float length() const { return frameCount > 0 ? (float)frameCount / fps : 0.0f; }

  // where the clock is: the audio's own playhead when it is running, the wall clock otherwise
  // The audio playhead is the clock whenever it is really moving. A device that opened but is
  // not running (no speakers, a dead backend) leaves the playhead at zero, and a picture frozen on
  // frame 1 would be worse than a picture that runs on the wall clock, so a stalled playhead hands
  // over to the wall clock after a quarter of a second and never takes it back.
  float clockNow() const {
    if(pinTime >= 0.0f) return pinTime;
    if(audioLive && audio) return audio->movieTime();
    return wallT;
  }

  int indexFor(float t) const {
    int i = (int)std::floor(t * fps);
    if(i < 0) i = 0;
    if(i >= frameCount) i = frameCount - 1;
    return i;
  }

  void update(float dt){
    if(!started || done) return;
    if(audio){
      float at = audio->movieTime();
      if(at >= 0.0f && at > lastAudioT + 0.0001f){
        lastAudioT = at; audioStallT = 0.0f; audioLive = true;
      } else if(audioLive){
        audioStallT += dt;
        if(audioStallT > 0.25f){ audioLive = false; wallT = std::max(wallT, lastAudioT); }
      }
    }
    if(pinTime < 0.0f && !audioLive) wallT += dt;
    float t = clockNow();
    if(t >= length()){ done = true; if(audio) audio->movieStop(); return; }
    int idx = indexFor(t);
    if(idx != lastIndex){
      lastIndex = idx;
      if(shownFrom < 0.0f) shownFrom = t;
      shownTo = t;
    }
  }

  bool finished() const { return done; }

  // Capture hook: decode one named frame on this thread and put it up, so a screenshot of the
  // cutscene does not depend on where the decode worker happens to be. Playback never uses this.
  bool showSingleFrame(float t){
    if(!prog || frameCount <= 0) return false;
    int idx = indexFor(t);
    char path[512];
    snprintf(path, sizeof path, "%sframe_%04d.jpg", framesDir.c_str(), idx + 1);
    int w = 0, h = 0, n = 0;
    unsigned char* px = stbi_load(path, &w, &h, &n, 4);
    if(!px) return false;
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, px);
    stbi_image_free(px);
    uploadedTex = tex[0];
    uploadedFor = idx;
    pinTime = t;
    fprintf(stderr, "cutscene-frame: %s (%dx%d) at %.2f s, frame %d of %d\n", path, w, h, t, idx + 1, frameCount);
    return true;
  }

  // Uploads the current frame if it is not up yet, then draws it letterboxed to its own aspect.
  void draw(int W, int H){
    if(!prog) return;
    int idx = indexFor(clockNow());
    int slot = idx % RING;
    bool have = false;
    {
      // Always hand back every frame the clock has already passed, not just when the one we want
      // is late: a slot held by a frame that will never be shown is a slot the decoder cannot use.
      std::lock_guard<std::mutex> lk(mu);
      bool freed = false;
      for(int i = 0; i < RING; i++)
        if(ring[i].filled && ring[i].idx < idx){ ring[i].filled = false; ring[i].idx = -1; freed = true; }
      if(freed) cvWork.notify_all();
      if(ring[slot].filled && ring[slot].idx == idx) have = true;
    }
    if(!have){
      // the decoder is behind this frame: keep the last good frame on screen rather than a hole
      if(uploadedFor >= 0) starved++;
      else { glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); }
    }
    if(have && uploadedFor != idx){
      auto u0 = std::chrono::steady_clock::now();
      glBindTexture(GL_TEXTURE_2D, tex[slot]);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, ring[slot].px.data());
      double ums = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - u0).count();
      uploadMsSum += ums; uploadN++;
      if((float)ums > uploadMsMax) uploadMsMax = (float)ums;
      uploadedFor = idx; uploadedTex = tex[slot]; shown++;
      {
        std::lock_guard<std::mutex> lk(mu);
        ring[slot].filled = false; ring[slot].idx = -1;
      }
      cvWork.notify_all();
    }
    if(!uploadedTex){ glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); return; }
    // letterbox: keep the cutscene's aspect whatever the window is
    float sa = (float)W / (float)H, fa = (float)fw / (float)fh;
    float x0 = -1.0f, x1 = 1.0f, y0 = -1.0f, y1 = 1.0f;
    if(sa > fa){ float k = fa / sa; x0 = -k; x1 = k; }
    else { float k = sa / fa; y0 = -k; y1 = k; }
    float quad[6][4] = {
      { x0, y0, 0.0f, 1.0f }, { x1, y0, 1.0f, 1.0f }, { x1, y1, 1.0f, 0.0f },
      { x0, y0, 0.0f, 1.0f }, { x1, y1, 1.0f, 0.0f }, { x0, y1, 0.0f, 0.0f },
    };
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, uploadedTex);
    glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
  }

  float decodeAvg() const { return decodeN ? (float)(decodeMsSum / (double)decodeN) : 0.0f; }
};
