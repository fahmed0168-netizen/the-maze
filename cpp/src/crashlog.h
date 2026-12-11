// MAZEBOUND - crash log. Header only, so both main() and the game can write to the same file.
// One line per step, flushed as it is written: a hard crash still leaves the last lines on disk.
#pragma once
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <csignal>
#include <exception>
#include <unistd.h>
#ifdef _WIN32
// No <windows.h> in here on purpose: its headers define near, far, IN, OUT, small and NEAR as
// macros, and the game uses every one of those as a variable name. These are the only two calls
// this file needs, declared by hand.
extern "C" __declspec(dllimport) void* __stdcall SetUnhandledExceptionFilter(void*);
extern "C" __declspec(dllimport) int __stdcall MessageBoxA(void*, const char*, const char*, unsigned);
struct CrashExcRecord {
  unsigned long ExceptionCode; unsigned long ExceptionFlags; void* ExceptionRecord;
  void* ExceptionAddress; unsigned long NumberParameters; unsigned long long ExceptionInformation[15];
};
struct CrashExcPointers { CrashExcRecord* ExceptionRecord; void* ContextRecord; };
#define CRASH_EXECUTE_HANDLER 1
#define CRASH_MB_ICONERROR 0x00000010u
#endif

namespace CrashLog {
inline FILE* f = nullptr;
inline char path[700] = {0};
inline char last[400] = "nothing yet";
inline char state[400] = "";

inline void open(const char* dir){
  snprintf(path, sizeof path, "%sMAZEBOUND-crash.log", dir ? dir : "");
  f = fopen(path, "w");
  if(f){
    fprintf(f, "MAZEBOUND crash log - flushed line by line, so a hard crash still leaves the tail\n");
    fflush(f);
  }
}
inline void note(const char* fmt, ...){
  if(!f) return;
  va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
  fputc('\n', f); fflush(f);
}
inline void doing(const char* fmt, ...){
  va_list a; va_start(a, fmt); vsnprintf(last, sizeof last, fmt, a); va_end(a);
  if(f){ fprintf(f, "  .. %s\n", last); fflush(f); }
}
inline void setState(const char* fmt, ...){
  va_list a; va_start(a, fmt); vsnprintf(state, sizeof state, fmt, a); va_end(a);
}
inline void writeTail(const char* why){
  if(f){
    fprintf(f, "\n*** %s ***\nLAST: %s\nSTATE: %s\n", why, last, state);
    fflush(f); fclose(f); f = nullptr;
  }
}
inline void pauseForUser(){
  fprintf(stderr, "\nMAZEBOUND stopped before it was finished.\nThe log is written next to the exe: %s\n", path);
#ifdef _WIN32
  fprintf(stderr, "Press ENTER to close this window.\n");
  fflush(stderr);
  int c; while((c = getchar()) != '\n' && c != EOF) {}
#else
  fflush(stderr);
#endif
}
inline void handler(int sig){
  char b[160];
  snprintf(b, sizeof b, "fatal signal %d", sig);
  writeTail(b);
  _exit(128 + sig);
}
inline void onTerminate(){
  writeTail("std::terminate");
  pauseForUser();
  abort();
}
#ifdef _WIN32
inline long __stdcall crashFilter(CrashExcPointers* e){
  char b[160];
  snprintf(b, sizeof b, "unhandled exception 0x%08lx", (unsigned long)e->ExceptionRecord->ExceptionCode);
  writeTail(b);
  MessageBoxA(nullptr,
    "MAZEBOUND stopped.\n\nThe crash log is next to the exe, called MAZEBOUND-crash.log.\n\nPress OK to close.",
    "MAZEBOUND", CRASH_MB_ICONERROR);
  return CRASH_EXECUTE_HANDLER;
}
#endif
inline void install(){
  signal(SIGSEGV, handler); signal(SIGABRT, handler);
  signal(SIGFPE, handler);  signal(SIGILL, handler);
  std::set_terminate(onTerminate);
#ifdef _WIN32
  SetUnhandledExceptionFilter((void*)&crashFilter);
#endif
}
}
