// THE MAZE - native C++ / OpenGL 3.3 rebuild.
// main() only sets up the platform and GL, then hands over to the game.
#include "platform.h"
#include "crashlog.h"
#ifndef MAZE_GLES2
#include "update.h"
#endif
#include <glad/gl.h>
#include <cstdio>
#include <cstring>
#include <string>

int gameRun(Platform* p, int argc, char** argv);

int main(int argc, char** argv){
#ifndef MAZE_GLES2
  // the update helper runs before any window, GL or asset: it only waits for the old game to go and
  // swaps the files. Nothing of the game is loaded in that pass.
  for(int i = 1; i + 2 < argc; i++){
    if(!strcmp(argv[i], "--apply-update")) return upd::runApply(argv[i + 1], atoi(argv[i + 2]));
  }
#endif
  CrashLog::open("");
  CrashLog::install();
  CrashLog::note("MAZEBOUND starting, %d arguments", argc);
  CrashLog::doing("creating the platform");
  Platform* p = createPlatform(argc, argv);
  CrashLog::doing("opening the window");
  if(!p->init(1280, 720, "MAZEBOUND")){ fprintf(stderr, "platform init failed\n"); CrashLog::note("platform init failed"); CrashLog::pauseForUser(); return 1; }
  CrashLog::note("window open");
  if(!gladLoadGLUserPtr((GLADuserptrloadfunc)([](void* up, const char* n) -> GLADapiproc {
        Platform* pl = (Platform*)up;
        return (GLADapiproc)pl->glProc(n);
      }), p)){ fprintf(stderr, "gladLoadGL failed\n"); CrashLog::note("gladLoadGL failed"); CrashLog::pauseForUser(); return 1; }
  CrashLog::note("GL loaded: %s | %s", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
  fprintf(stderr, "GL %s | %s\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
  CrashLog::doing("in the game loop");
  int rc = gameRun(p, argc, argv);
  CrashLog::note("gameRun returned %d", rc);
  if(rc != 0){
    CrashLog::writeTail("exited with an error");
    CrashLog::pauseForUser();
  }
  return rc;
}
