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
void mazeGLES2SelfCheck();
