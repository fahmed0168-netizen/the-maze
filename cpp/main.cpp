// THE MAZE - native C++ / OpenGL 3.3 rebuild.
// main() only sets up the platform and GL, then hands over to the game.
#include "platform.h"
#include <glad/gl.h>
#include <cstdio>
#include <cstring>
#include <string>

int gameRun(Platform* p, int argc, char** argv);

int main(int argc, char** argv){
  Platform* p = createPlatform(argc, argv);
  if(!p->init(1280, 720, "MAZEBOUND")){ fprintf(stderr, "platform init failed\n"); return 1; }
  if(!gladLoadGLUserPtr((GLADuserptrloadfunc)([](void* up, const char* n) -> GLADapiproc {
        Platform* pl = (Platform*)up;
        return (GLADapiproc)pl->glProc(n);
      }), p)){ fprintf(stderr, "gladLoadGL failed\n"); return 1; }
  fprintf(stderr, "GL %s | %s\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));
  int rc = gameRun(p, argc, argv);
  return rc;
}
