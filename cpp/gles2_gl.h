// OpenGL ES 2.0 compatibility layer for the mobile target.
//
// The game is written against desktop GL 3.3 through glad. On a Mali-400 class GPU only ES 2.0 exists,
// so this layer keeps the game code unchanged and does four things instead:
//   * translates the "#version 330 core" shaders to GLSL ES 1.00 when they are handed to GL
//   * emulates vertex array objects, which ES 2.0 does not have
//   * maps desktop-only formats and calls (RGBA8, depth24-stencil, multisample storage, blit, readbuffer)
//   * records the state each VAO held, so binding it again restores the same attribute setup
#pragma once
#include <glad/gl.h>
// Called from the ES 2.0 loader for every entry point: returns a shim where ES 2.0 needs one, the real
// pointer everywhere else.
GLADapiproc mazeGLES2Resolve(const char* name, GLADapiproc real);
// The driver's own pointer for a name: dlopen("libGLESv2.so") + dlsym first, then eglGetProcAddress.
// Android does not require eglGetProcAddress to return core ES 2.0 functions, and Mali returns NULL
// for many of them, so dlsym on the library handle is the primary route.
void* mazeGLES2DriverSym(const char* name);
// glad decides which entry points to load from the GL version string. A phone reports "OpenGL ES 2.0",
// so glad loads nothing from GL 3.0 up - and that includes the framebuffer objects, which are core in
// ES 2.0. This fills those slots from the driver (or from the ES 2.0 shims where ES 2.0 has no such
// call), and writes the names it could not supply into missingOut. Returns how many it filled.
int mazeGLES2FillMissing(char* missingOut, unsigned long cap);
void mazeGLES2SelfCheck();
