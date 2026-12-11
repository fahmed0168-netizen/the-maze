// In-game updates: see update.h for the shape of it.
//
// Threads: one worker at a time (check, then download). It owns all the network and file work and
// publishes its progress into atomics; the game only ever reads a copy through upd::state().
#include "update.h"

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <process.h>
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <unistd.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <signal.h>
#  include <fcntl.h>
#  include <errno.h>
#endif

#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/sha256.h"
#include "mbedtls/error.h"
#include "ca_bundle.h"
#include "miniz.h"

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <functional>
#include <algorithm>

namespace upd {

// ---------------------------------------------------------------- the build this exe is
static const char* kVersion = "3.19.53";
static const char* kBuild   = "b4";
static const char* kMarker  = "MAZEBOUND-BUILD:v3.19.53-b4";

const char* version(){ return kVersion; }
const char* build(){ return kBuild; }
const char* marker(){ return kMarker; }

static double nowDouble();

// ---------------------------------------------------------------- small helpers
static std::string lower(std::string s){ for(char& c : s) if(c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }

static bool readWholeFile(const std::string& path, std::string& out){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  if(n < 0 || n > (long)(8 << 20)){ fclose(f); return false; }
  out.resize((size_t)n);
  size_t got = n ? fread(&out[0], 1, (size_t)n, f) : 0;
  fclose(f);
  out.resize(got);
  return true;
}

static bool writeWholeFile(const std::string& path, const std::string& data){
  FILE* f = fopen(path.c_str(), "wb");
  if(!f) return false;
  bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
  fclose(f);
  return ok;
}

static bool fileSize(const std::string& path, long long& n){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  fseek(f, 0, SEEK_END); n = (long long)ftell(f); fclose(f);
  return n >= 0;
}

static bool exists(const std::string& path){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return false;
  fclose(f);
  return true;
}

static std::string dirOf(const std::string& p){
  size_t s = p.find_last_of("/\\");
  return s == std::string::npos ? std::string(".") : p.substr(0, s);
}

static bool makeDir(const std::string& path){
#ifdef _WIN32
  return CreateDirectoryA(path.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
#else
  return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

static bool makeDirs(const std::string& path){
  std::string cur;
  for(size_t i = 0; i < path.size(); i++){
    char c = path[i];
    cur += c;
    if(c == '/' || c == '\\'){ if(cur.size() > 1) makeDir(cur.substr(0, cur.size() - 1)); }
  }
  return makeDir(path);
}

static std::string hexOf(const unsigned char* p, size_t n){
  static const char* d = "0123456789abcdef";
  std::string s;
  s.reserve(n * 2);
  for(size_t i = 0; i < n; i++){ s += d[p[i] >> 4]; s += d[p[i] & 15]; }
  return s;
}

static std::string sha256File(const std::string& path){
  FILE* f = fopen(path.c_str(), "rb");
  if(!f) return std::string();
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  std::vector<unsigned char> buf(64 * 1024);
  size_t got;
  while((got = fread(buf.data(), 1, buf.size(), f)) > 0) mbedtls_sha256_update(&c, buf.data(), got);
  fclose(f);
  unsigned char out[32];
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
  return hexOf(out, 32);
}

// ---------------------------------------------------------------- the log
static std::string g_dir;                 // the game folder
static std::string g_logPath;
static std::mutex g_logMutex;

static void logLine(const char* fmt, ...){
  std::lock_guard<std::mutex> lk(g_logMutex);
  if(g_logPath.empty()) return;
  FILE* f = fopen(g_logPath.c_str(), "ab");
  if(!f) return;
  char t[32];
  time_t now = time(nullptr);
  struct tm tmv;
#ifdef _WIN32
  localtime_s(&tmv, &now);
#else
  localtime_r(&now, &tmv);
#endif
  strftime(t, sizeof t, "%Y-%m-%d %H:%M:%S", &tmv);
  fprintf(f, "%s  ", t);
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fputc('\n', f);
  fclose(f);
}

// ---------------------------------------------------------------- state the menu reads
static std::mutex g_mutex;
static State g_state;                      // guarded by g_mutex
static Info g_offer;                       // guarded by g_mutex
static std::atomic<bool> g_workerOn{false};
static std::atomic<bool> g_cancel{false};
static std::atomic<bool> g_haveOffer{false};
static std::atomic<bool> g_ready{false};
static std::string g_assetsId;             // this install's asset set id, guarded by g_mutex

static void setState(int phase, const std::string& msg){
  std::lock_guard<std::mutex> lk(g_mutex);
  g_state.phase = phase;
  g_state.msg = msg;
}

State state(){
  std::lock_guard<std::mutex> lk(g_mutex);
  return g_state;
}

bool available(){
  return g_ready.load() || g_haveOffer.load();
}

// ---------------------------------------------------------------- sockets and TLS
#ifdef _WIN32
typedef SOCKET Sock;
static const Sock SOCK_BAD = INVALID_SOCKET;
#else
typedef int Sock;
static const Sock SOCK_BAD = -1;
#endif

static bool sockInit(){
  static bool done = false;
#ifdef _WIN32
  static bool ok = false;
  if(!done){ WSADATA w; ok = WSAStartup(0x202, &w) == 0; done = true; }
  return ok;
#else
  (void)done;
  return true;
#endif
}

static void sockClose(Sock s){
  if(s == SOCK_BAD) return;
#ifdef _WIN32
  closesocket(s);
#else
  ::close(s);
#endif
}

struct Conn {
  Sock s = SOCK_BAD;
  bool tls = false, allocd = false;
  std::string err;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509_crt ca;

  static int bioSend(void* ctx, const unsigned char* b, size_t n){
    Sock s = *(Sock*)ctx;
    int r = (int)::send(s, (const char*)b, (int)n, 0);
    if(r > 0) return r;
    return MBEDTLS_ERR_NET_SEND_FAILED;
  }
  static int bioRecv(void* ctx, unsigned char* b, size_t n){
    Sock s = *(Sock*)ctx;
    int r = (int)::recv(s, (char*)b, (int)n, 0);
    if(r > 0) return r;
    if(r == 0) return MBEDTLS_ERR_NET_CONN_RESET;
    return MBEDTLS_ERR_NET_RECV_FAILED;
  }

  bool open(const std::string& host, int port, bool useTls){
    close();
    if(!sockInit()){ err = "no sockets"; return false; }
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    char portStr[16];
    snprintf(portStr, sizeof portStr, "%d", port);
    if(getaddrinfo(host.c_str(), portStr, &hints, &res) != 0 || !res){ err = "cannot resolve " + host; return false; }
    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if(s == SOCK_BAD){ freeaddrinfo(res); err = "no socket"; return false; }
    // non-blocking connect with a hard deadline, then back to blocking with a receive timeout
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
    int rc = ::connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    bool connected = rc == 0;
    if(!connected){
      fd_set wf, ef;
      FD_ZERO(&wf); FD_SET(s, &wf);
      FD_ZERO(&ef); FD_SET(s, &ef);
      struct timeval tv;
      tv.tv_sec = 6; tv.tv_usec = 0;
      int sel = select((int)(s + 1), nullptr, &wf, &ef, &tv);
      connected = sel > 0 && FD_ISSET(s, &wf);
    }
    if(!connected){ err = "cannot connect to " + host; sockClose(s); s = SOCK_BAD; return false; }
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
    // a stalled server must never hang the worker for ever
#ifdef _WIN32
    DWORD tmo = 20000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof tmo);
    u_long blk = 0;
    ioctlsocket(s, FIONBIO, &blk);
#else
    struct timeval rt;
    rt.tv_sec = 20; rt.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &rt, sizeof rt);
    fcntl(s, F_SETFL, fl);
#endif
    tls = useTls;
    if(!tls) return true;

    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&ent); mbedtls_ctr_drbg_init(&drbg); mbedtls_x509_crt_init(&ca);
    allocd = true;
    if(mbedtls_x509_crt_parse(&ca, (const unsigned char*)kCaBundlePem, sizeof kCaBundlePem) != 0){ err = "bad ca list"; return false; }
    const char* pers = "mazebound-update";
    if(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)pers, strlen(pers)) != 0){ err = "rng failed"; return false; }
    if(mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0){ err = "tls config"; return false; }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &ca, nullptr);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    if(mbedtls_ssl_setup(&ssl, &conf) != 0){ err = "tls setup"; return false; }
    mbedtls_ssl_set_hostname(&ssl, host.c_str());
    mbedtls_ssl_set_bio(&ssl, &s, bioSend, bioRecv, nullptr);
    for(;;){
      int r = mbedtls_ssl_handshake(&ssl);
      if(r == 0) break;
      if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
      char e[128];
      mbedtls_strerror(r, e, sizeof e);
      err = std::string("tls: ") + e;
      return false;
    }
    return true;
  }

  int readSome(char* b, int n){
    if(!tls){
      int r = (int)::recv(s, b, n, 0);
      return r;
    }
    for(;;){
      int r = mbedtls_ssl_read(&ssl, (unsigned char*)b, (size_t)n);
      if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
      if(r < 0) return -1;
      return r;
    }
  }

  bool writeAll(const char* b, int n){
    if(!tls) return ::send(s, b, n, 0) == n;
    int off = 0;
    while(off < n){
      int r = mbedtls_ssl_write(&ssl, (const unsigned char*)b + off, (size_t)(n - off));
      if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
      if(r <= 0) return false;
      off += r;
    }
    return true;
  }

  void close(){
    if(allocd){
      mbedtls_ssl_close_notify(&ssl);
      mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf);
      mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&ent); mbedtls_x509_crt_free(&ca);
      allocd = false;
    }
    if(s != SOCK_BAD){ sockClose(s); s = SOCK_BAD; }
  }
};

struct Url { bool tls = true; std::string host, path; int port = 443; };

static bool parseUrl(const std::string& url, Url& u){
  std::string s = url;
  if(s.compare(0, 8, "https://") == 0){ u.tls = true; s = s.substr(8); }
  else if(s.compare(0, 7, "http://") == 0){ u.tls = false; s = s.substr(7); }
  else return false;
  size_t slash = s.find('/');
  std::string hostPort = slash == std::string::npos ? s : s.substr(0, slash);
  u.path = slash == std::string::npos ? "/" : s.substr(slash);
  size_t colon = hostPort.find(':');
  if(colon != std::string::npos){
    u.host = hostPort.substr(0, colon);
    u.port = atoi(hostPort.c_str() + colon + 1);
  } else {
    u.host = hostPort;
    u.port = u.tls ? 443 : 80;
  }
  return !u.host.empty();
}

// one GET, following redirects. The body goes to bodyFn in pieces so a 35 MB zip never has to sit in
// memory, and bodyFn returning false aborts the transfer.
static bool httpGet(const std::string& url0, const std::string& extraHeaders, int& code, std::string& err,
                    const std::function<bool(const char*, size_t)>& bodyFn, long long* lenOut){
  std::string url = url0;
  code = 0;
  for(int hop = 0; hop < 6; hop++){
    Url u;
    if(!parseUrl(url, u)){ err = "bad url"; return false; }
    Conn c;
    if(!c.open(u.host, u.port, u.tls)){ err = c.err; c.close(); return false; }
    std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + u.host;
    if(u.port != (u.tls ? 443 : 80)) req += ":" + std::to_string(u.port);
    req += "\r\nUser-Agent: MAZEBOUND/" + std::string(kVersion) + "-" + kBuild +
           "\r\nAccept: application/vnd.github+json\r\nConnection: close\r\n" + extraHeaders + "\r\n";
    if(!c.writeAll(req.data(), (int)req.size())){ err = "send failed"; c.close(); return false; }

    // headers
    std::string head;
    char buf[8192];
    size_t hdrEnd = std::string::npos;
    while(hdrEnd == std::string::npos){
      int r = c.readSome(buf, (int)sizeof buf);
      if(r <= 0){ err = "no response"; c.close(); return false; }
      head.append(buf, (size_t)r);
      hdrEnd = head.find("\r\n\r\n");
      if(head.size() > 128 * 1024){ err = "response headers too large"; c.close(); return false; }
    }
    size_t sp1 = head.find(' ');
    code = sp1 == std::string::npos ? 0 : atoi(head.c_str() + sp1 + 1);
    std::string headLower = lower(head);
    // a redirect: GitHub sends the asset to another host, so the next hop re-connects
    if(code == 301 || code == 302 || code == 303 || code == 307 || code == 308){
      size_t lp = headLower.find("\r\nlocation:");
      if(lp == std::string::npos){ err = "redirect without a location"; c.close(); return false; }
      size_t vs = head.find(':', lp + 2) + 1;
      while(vs < head.size() && (head[vs] == ' ' || head[vs] == '\t')) vs++;
      size_t ve = head.find("\r\n", vs);
      std::string loc = head.substr(vs, ve - vs);
      c.close();
      if(loc.compare(0, 8, "https://") != 0 && loc.compare(0, 7, "http://") != 0){
        // relative redirect: same host and scheme
        loc = (u.tls ? "https://" : "http://") + u.host + loc;
      }
      url = loc;
      continue;
    }
    if(code != 200 && code != 206){ err = "http " + std::to_string(code); c.close(); return false; }

    bool chunked = headLower.find("transfer-encoding: chunked") != std::string::npos;
    long long contentLen = -1;
    {
      size_t cp = headLower.find("\r\ncontent-length:");
      if(cp != std::string::npos) contentLen = atoll(head.c_str() + cp + 17);
    }
    if(lenOut) *lenOut = contentLen;

    // the first body bytes may already be in `head`
    std::string body = head.substr(hdrEnd + 4);
    auto feed = [&](const char* p, size_t n) -> bool { return n == 0 || bodyFn(p, n); };

    if(!chunked){
      long long got = 0;
      if(!feed(body.data(), body.size())){ c.close(); return false; }
      got += (long long)body.size();
      // stop at the length the server promised: GitHub keeps the socket open after the body even
      // when the request said Connection: close, and waiting for an EOF that never comes cost 20 s
      while(contentLen < 0 || got < contentLen){
        int r = c.readSome(buf, (int)sizeof buf);
        if(r == 0) break;
        if(r < 0){
          if(contentLen >= 0 && got >= contentLen) break;      // the body is complete, the socket stalled
          err = "read failed";
          c.close();
          return false;
        }
        if(!feed(buf, (size_t)r)){ c.close(); return false; }
        got += r;
      }
      c.close();
      return true;
    }
    // chunked: decode here so the caller sees plain bytes
    std::string pending = body;
    auto fill = [&]() -> int {
      int r = c.readSome(buf, (int)sizeof buf);
      if(r > 0) pending.append(buf, (size_t)r);
      return r;
    };
    for(;;){
      size_t nl;
      while((nl = pending.find("\r\n")) == std::string::npos){ int r = fill(); if(r <= 0){ err = "truncated chunk header"; c.close(); return false; } }
      std::string szs = pending.substr(0, nl);
      size_t semi = szs.find(';');
      if(semi != std::string::npos) szs = szs.substr(0, semi);
      long sz = strtol(szs.c_str(), nullptr, 16);
      pending.erase(0, nl + 2);
      if(sz == 0){ c.close(); return true; }
      while((long)pending.size() < sz + 2){ int r = fill(); if(r <= 0){ err = "truncated chunk"; c.close(); return false; } }
      if(!feed(pending.data(), (size_t)sz)){ c.close(); return false; }
      pending.erase(0, (size_t)sz + 2);
    }
  }
  err = "too many redirects";
  return false;
}

static bool httpGetString(const std::string& url, std::string& out, int& code, std::string& err){
  out.clear();
  bool ok = httpGet(url, std::string(), code, err,
                    [&](const char* p, size_t n){ out.append(p, n); return out.size() < (8u << 20); }, nullptr);
  return ok;
}

// ---------------------------------------------------------------- reading GitHub's JSON
static std::vector<std::pair<size_t, size_t>> objectsInArray(const std::string& s){
  std::vector<std::pair<size_t, size_t>> out;
  size_t arr = s.find('[');
  if(arr == std::string::npos) return out;
  int depth = 0;
  size_t start = 0;
  bool inStr = false, esc = false;
  for(size_t i = arr; i < s.size(); i++){
    char c = s[i];
    if(inStr){
      if(esc) esc = false;
      else if(c == '\\') esc = true;
      else if(c == '"') inStr = false;
      continue;
    }
    if(c == '"'){ inStr = true; continue; }
    if(c == '{'){ if(depth == 0) start = i; depth++; }
    else if(c == '}'){ depth--; if(depth == 0) out.push_back({start, i + 1}); }
    else if(c == ']' && depth == 0) break;
  }
  return out;
}

static bool jsonString(const std::string& s, const char* key, std::string& out){
  std::string pat = std::string("\"") + key + "\":";
  size_t p = s.find(pat);
  if(p == std::string::npos) return false;
  p += pat.size();
  while(p < s.size() && (s[p] == ' ' || s[p] == '\t')) p++;
  if(p >= s.size() || s[p] != '"') return false;
  p++;
  out.clear();
  while(p < s.size() && s[p] != '"'){
    if(s[p] == '\\' && p + 1 < s.size()){ out += s[p + 1]; p += 2; continue; }
    out += s[p++];
  }
  return true;
}

static bool jsonNumber(const std::string& s, const char* key, long long& out){
  std::string pat = std::string("\"") + key + "\":";
  size_t p = s.find(pat);
  if(p == std::string::npos) return false;
  p += pat.size();
  while(p < s.size() && (s[p] == ' ' || s[p] == '\t')) p++;
  if(p >= s.size() || (s[p] < '0' || s[p] > '9')) return false;
  out = atoll(s.c_str() + p);
  return true;
}

// ---------------------------------------------------------------- versions
struct Ver { int a = 0, b = 0, c = 0, build = 1; bool cpp = false, ok = false; };

static Ver parseTag(const std::string& tag){
  Ver v;
  const char* p = tag.c_str();
  if(*p == 'v' || *p == 'V') p++;
  int n = sscanf(p, "%d.%d.%d", &v.a, &v.b, &v.c);
  if(n != 3) return v;
  v.ok = true;
  v.cpp = tag.find("-cpp") != std::string::npos;
  size_t bp = tag.find("-b");
  if(bp != std::string::npos && bp + 2 < tag.size() && isdigit((unsigned char)tag[bp + 2])) v.build = atoi(tag.c_str() + bp + 2);
  return v;
}

static bool newerThan(const Ver& a, const Ver& b){
  if(a.a != b.a) return a.a > b.a;
  if(a.b != b.b) return a.b > b.b;
  if(a.c != b.c) return a.c > b.c;
  return a.build > b.build;
}

static std::string g_curVersion = kVersion, g_curBuild = kBuild;
void debugSetCurrent(const std::string& version, const std::string& build){ g_curVersion = version; g_curBuild = build; }

static Ver currentVersion(){ return parseTag(std::string("v") + g_curVersion + "-cpp-" + g_curBuild); }

void debugFakeOffer(int phase, const char* version, const char* build, long long size, bool exeOnly, const char* title){
  std::lock_guard<std::mutex> lk(g_mutex);
  g_state.phase = phase;
  g_state.version = version ? version : "";
  g_state.build = build ? build : "";
  g_state.size = size;
  g_state.exeOnly = exeOnly;
  g_state.title = title ? title : "";
  g_state.done = size / 3;
  g_state.total = size;
  g_state.kbps = 182.0f;
  g_offer.version = g_state.version;
  g_offer.build = g_state.build;
  g_offer.size = size;
  g_offer.exeOnly = exeOnly;
  g_offer.url = "https://example.invalid/pkg.zip";
  g_haveOffer = true;
  g_ready = (phase == PH_READY);
}

// ---------------------------------------------------------------- paths
static std::string dirUpdate(){ return g_dir + "/update"; }
static std::string pathPart(){ return dirUpdate() + "/dl.part"; }
static std::string pathPkg(){ return dirUpdate() + "/pkg.zip"; }
static std::string pathPkgTxt(){ return dirUpdate() + "/pkg.txt"; }
static std::string pathStage(){ return dirUpdate() + "/stage"; }
static std::string pathCheck(){ return dirUpdate() + "/last-check.txt"; }
static std::string pathApplied(){ return dirUpdate() + "/just-applied.txt"; }
static std::string exeName(){
#ifdef _WIN32
  return "MAZEBOUND.exe";
#else
  return "MAZEBOUND";
#endif
}
static std::string pathExe(){ return g_dir + "/" + exeName(); }

// a staged package that is already on disk, so a restart does not download it again
static void restoreStaged(){
  std::string t;
  if(!exists(pathPkg()) || !readWholeFile(pathPkgTxt(), t)) return;
  std::string v, b, sha, exeOnly;
  for(size_t i = 0; i < t.size();){
    size_t e = t.find('\n', i);
    if(e == std::string::npos) e = t.size();
    std::string line = t.substr(i, e - i);
    if(line.compare(0, 2, "v ") == 0) v = line.substr(2);
    else if(line.compare(0, 2, "b ") == 0) b = line.substr(2);
    else if(line.compare(0, 4, "sha ") == 0) sha = line.substr(4);
    else if(line.compare(0, 5, "exe ") == 0) exeOnly = line.substr(4);
    i = e + 1;
  }
  if(v.empty()) return;
  std::lock_guard<std::mutex> lk(g_mutex);
  g_state.version = v;
  g_state.build = b;
  g_state.exeOnly = exeOnly == "1";
  g_state.phase = PH_READY;
  g_state.msg = "downloaded and checked";
  g_ready = true;
}

// ---------------------------------------------------------------- the check
static std::string g_repo = "fahmed0168-netizen/the-maze";

static void workerCheck(bool force){
  setState(PH_CHECKING, "checking for a newer build");
  std::string cache;
  if(!force && readWholeFile(pathCheck(), cache)){
    double last = atof(cache.c_str());
    if(nowDouble() - last < 3600.0){
      logLine("check skipped, last one was %.0f s ago", nowDouble() - last);
      setState(PH_IDLE, "");
      g_workerOn = false;
      return;
    }
  }
  std::string body, err;
  int code = 0;
  std::string url = "https://api.github.com/repos/" + g_repo + "/releases?per_page=10";
  if(!httpGetString(url, body, code, err)){
    logLine("check failed: %s (http %d)", err.c_str(), code);
    setState(PH_IDLE, "");
    g_workerOn = false;
    return;
  }
  { char n[32]; snprintf(n, sizeof n, "%.0f", nowDouble()); writeWholeFile(pathCheck(), n); }

  Ver best;
  std::string bestTag, bestTitle, bestZipUrl, bestZipName, bestZipSha, bestExeUrl, bestExeName, bestExeSha, bestIdAsset;
  long long bestZipSize = 0, bestExeSize = 0;
  bool bestHasZip = false, bestHasExe = false, bestAssetsMatch = false;

  auto objs = objectsInArray(body);
  for(size_t i = 0; i < objs.size(); i++){
    std::string rel = body.substr(objs[i].first, objs[i].second - objs[i].first);
    std::string tag, name, draft, pre;
    if(!jsonString(rel, "tag_name", tag)) continue;
    jsonString(rel, "name", name);
    jsonString(rel, "draft", draft);
    jsonString(rel, "prerelease", pre);
    if(draft == "true" || pre == "true") continue;
    Ver v = parseTag(tag);
    if(!v.ok || !v.cpp) continue;
    if(!newerThan(v, currentVersion())) continue;
    if(best.ok && !newerThan(v, best)) continue;

    // its assets
    std::string zUrl, zName, zSha, eUrl, eName, eSha, idName;
    long long zSize = 0, eSize = 0;
    bool hasZip = false, hasExe = false, assetsMatch = false;
    size_t ap = rel.find("\"assets\":");
    if(ap != std::string::npos){
      auto as = objectsInArray(rel.substr(ap));
      for(size_t k = 0; k < as.size(); k++){
        std::string a = rel.substr(ap + as[k].first, as[k].second - as[k].first);
        std::string an, asha, aurl;
        long long asz = 0;
        if(!jsonString(a, "name", an)) continue;
        jsonString(a, "digest", asha);
        jsonString(a, "browser_download_url", aurl);
        jsonNumber(a, "size", asz);
        if(asha.compare(0, 7, "sha256:") == 0) asha = asha.substr(7);
        std::string anl = lower(an);
        if(anl.size() > 8 && anl.compare(anl.size() - 8, 8, "-exe.zip") == 0){
          hasExe = !asha.empty(); eUrl = aurl; eName = an; eSha = asha; eSize = asz;
        } else if(anl.size() > 4 && anl.compare(anl.size() - 4, 4, ".zip") == 0){
          hasZip = !asha.empty(); zUrl = aurl; zName = an; zSha = asha; zSize = asz;
        } else if(anl.compare(0, 7, "assets-") == 0 && anl.size() > 11 && anl.compare(anl.size() - 4, 4, ".txt") == 0){
          idName = an.substr(7, an.size() - 11);
        }
      }
    }
    if(!hasZip && !hasExe) continue;
    {
      std::lock_guard<std::mutex> lk(g_mutex);
      assetsMatch = !g_assetsId.empty() && !idName.empty() && lower(idName) == lower(g_assetsId);
    }
    best = v; bestTag = tag; bestTitle = name;
    bestZipUrl = zUrl; bestZipName = zName; bestZipSha = zSha; bestZipSize = zSize; bestHasZip = hasZip;
    bestExeUrl = eUrl; bestExeName = eName; bestExeSha = eSha; bestExeSize = eSize; bestHasExe = hasExe;
    bestAssetsMatch = assetsMatch;
  }

  if(!best.ok){
    logLine("check: nothing newer than v%s-%s", kVersion, kBuild);
    setState(PH_UPTODATE, "you are on the newest build");
    g_workerOn = false;
    return;
  }
  bool useExe = bestHasExe && bestAssetsMatch;
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_offer = Info();
    g_offer.version = bestTag;
    {
      // the version without the v and the -cpp-bN tail
      size_t dash = bestTag.find("-cpp");
      g_offer.version = dash == std::string::npos ? bestTag : bestTag.substr(1, dash - 1);
    }
    g_offer.build = std::string("b") + std::to_string(best.build);
    g_offer.title = bestTitle;
    g_offer.exeOnly = useExe;
    g_offer.fullAlso = bestHasZip;
    if(useExe){
      g_offer.url = bestExeUrl; g_offer.asset = bestExeName; g_offer.sha = bestExeSha; g_offer.size = bestExeSize;
    } else {
      g_offer.url = bestZipUrl; g_offer.asset = bestZipName; g_offer.sha = bestZipSha; g_offer.size = bestZipSize;
    }
    g_offer.fullUrl = bestZipUrl; g_offer.fullAsset = bestZipName; g_offer.fullSha = bestZipSha; g_offer.fullSize = bestZipSize;
    g_state.version = g_offer.version;
    g_state.build = g_offer.build;
    g_state.title = g_offer.title;
    g_state.size = g_offer.size;
    g_state.exeOnly = useExe;
    g_state.phase = PH_OFFER;
    g_state.msg = "";
  }
  g_haveOffer = true;
  logLine("check: %s is newer, offering %s (%s, %lld bytes)", bestTag.c_str(),
          useExe ? bestExeName.c_str() : bestZipName.c_str(), useExe ? "exe only" : "full package", (long long)g_state.size);
  g_workerOn = false;
}

// ---------------------------------------------------------------- the download
static double nowDouble(){
#ifdef _WIN32
  return (double)GetTickCount64() / 1000.0;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

static void workerDownload(){
  Info off;
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    off = g_offer;
  }
  if(off.url.empty()){ setState(PH_FAILED, "nothing to download"); g_workerOn = false; return; }
  setState(PH_DOWNLOADING, "downloading");

  long long have = 0;
  if(!fileSize(pathPart(), have)) have = 0;
  if(off.size > 0 && have >= off.size) have = 0;      // a stale complete file: start again
  FILE* f = fopen(pathPart().c_str(), have > 0 ? "r+b" : "wb");
  if(!f){ setState(PH_FAILED, "cannot write to the game folder"); g_workerOn = false; return; }
  if(have > 0) fseek(f, (long)have, SEEK_SET);

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  if(have > 0){
    // hash what is already on disk so a resumed download still verifies end to end
    FILE* rf = fopen(pathPart().c_str(), "rb");
    if(rf){
      std::vector<unsigned char> buf(64 * 1024);
      long long left = have;
      size_t got;
      while(left > 0 && (got = fread(buf.data(), 1, (size_t)std::min<long long>((long long)buf.size(), left), rf)) > 0){
        mbedtls_sha256_update(&sha, buf.data(), got);
        left -= (long long)got;
      }
      fclose(rf);
    }
  }

  long long done = have;
  double t0 = nowDouble(), lastT = t0;
  long long lastDone = have;
  float kbps = 0.0f;
  bool writeFail = false;
  bool first = true;

  std::string extra;
  if(have > 0){
    extra = "Range: bytes=" + std::to_string(have) + "-\r\n";
    logLine("download: resuming at %lld of %lld bytes", have, off.size);
  }
  int code = 0;
  std::string err;
  bool ok = httpGet(off.url, extra, code, err, [&](const char* p, size_t n) -> bool {
    if(g_cancel.load()) return false;
    if(first){
      first = false;
      if(code == 200 && have > 0){
        // the server ignored the range: start again rather than glue two halves together
        fclose(f);
        f = fopen(pathPart().c_str(), "wb");
        if(!f){ writeFail = true; return false; }
        have = 0; done = 0;
        mbedtls_sha256_free(&sha);
        mbedtls_sha256_init(&sha);
        mbedtls_sha256_starts(&sha, 0);
      }
      logLine("download: server answered %d%s", code, (code == 206 ? " (range honoured)" : " (no range, starting again)"));
      if(code == 206 && off.size > 0){
        std::lock_guard<std::mutex> lk(g_mutex);
        g_state.total = off.size;
      }
    }
    if(fwrite(p, 1, n, f) != n){ writeFail = true; return false; }
    mbedtls_sha256_update(&sha, (const unsigned char*)p, n);
    done += (long long)n;
    double now = nowDouble();
    if(now - lastT > 0.5){
      kbps = (float)((double)(done - lastDone) / (now - lastT) / 1024.0);
      lastT = now; lastDone = done;
      std::lock_guard<std::mutex> lk(g_mutex);
      g_state.done = done;
      g_state.kbps = kbps;
      if(off.size > 0) g_state.total = off.size;
    }
    return true;
  }, nullptr);
  fflush(f);
  fclose(f);

  if(g_cancel.load()){
    logLine("download cancelled at %lld bytes", done);
    mbedtls_sha256_free(&sha);
    setState(PH_OFFER, "cancelled, the part file is kept");
    g_workerOn = false;
    return;
  }
  if(writeFail || !ok){
    logLine("download failed: %s (http %d) at %lld bytes", err.c_str(), code, done);
    mbedtls_sha256_free(&sha);
    setState(PH_FAILED, "download interrupted, press resume to carry on");
    g_workerOn = false;
    return;
  }
  unsigned char dig[32];
  mbedtls_sha256_finish(&sha, dig);
  mbedtls_sha256_free(&sha);
  std::string got = hexOf(dig, 32);
  // verify from the file on disk too: the hash above covers the bytes we meant to write
  std::string onDisk = sha256File(pathPart());
  std::string want = lower(off.sha);
  if(got != want || onDisk != want){
    logLine("hash mismatch: streamed %s, on disk %s, expected %s - discarding", got.c_str(), onDisk.c_str(), want.c_str());
    remove(pathPart().c_str());
    setState(PH_FAILED, "the download did not match the published checksum, your build is unchanged");
    g_workerOn = false;
    return;
  }
  logLine("download ok: %lld bytes, sha256 %s", done, got.c_str());
  remove(pathPkg().c_str());
  if(rename(pathPart().c_str(), pathPkg().c_str()) != 0){
    setState(PH_FAILED, "cannot finish the download in the game folder");
    g_workerOn = false;
    return;
  }
  std::string txt = "v " + off.version + "\nb " + off.build + "\nsha " + want + "\nexe " + (off.exeOnly ? "1" : "0") + "\n";
  writeWholeFile(pathPkgTxt(), txt);
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_state.done = done;
    g_state.total = done;
    g_state.phase = PH_READY;
    g_state.msg = "downloaded and checked";
  }
  g_ready = true;
  g_workerOn = false;
}

// ---------------------------------------------------------------- unpacking and checking the exe
static std::string sanitiseEntry(const char* name){
  std::string s = name ? name : "";
  for(char& c : s) if(c == '\\') c = '/';
  if(s.find("..") != std::string::npos) return std::string();
  while(!s.empty() && s[0] == '/') s.erase(0, 1);
  return s;
}

static bool unpackTo(const std::string& zipPath, const std::string& outDir, std::string& err){
  mz_zip_archive z;
  memset(&z, 0, sizeof z);
  if(!mz_zip_reader_init_file(&z, zipPath.c_str(), 0)){ err = "the package will not open"; return false; }
  int n = (int)mz_zip_reader_get_num_files(&z);
  int wrote = 0;
  for(int i = 0; i < n; i++){
    mz_zip_archive_file_stat st;
    if(!mz_zip_reader_file_stat(&z, i, &st)) continue;
    std::string rel = sanitiseEntry(st.m_filename);
    if(rel.empty()) continue;
    std::string full = outDir + "/" + rel;
    if(st.m_is_directory || (!rel.empty() && rel.back() == '/')){ makeDirs(full); continue; }
    makeDirs(dirOf(full));
    if(!mz_zip_reader_extract_to_file(&z, i, full.c_str(), 0)){ err = "cannot write " + rel; mz_zip_reader_end(&z); return false; }
    wrote++;
  }
  mz_zip_reader_end(&z);
  if(wrote == 0){ err = "the package was empty"; return false; }
  return true;
}

// the guard that matters: a package can be intact and still carry the wrong exe
static bool validateExe(const std::string& path, const std::string& wantVersion, const std::string& wantBuild, std::string& err){
  std::string data;
  long long n = 0;
  if(!fileSize(path, n) || n < 500 * 1024){ err = "the new exe is too small"; return false; }
  long long cur = 0;
  if(fileSize(pathExe(), cur) && cur > 0){
    if(n < cur / 2 || n > cur * 2){ err = "the new exe is not the size it should be"; return false; }
  }
  if(!readWholeFile(path, data)){
    // readWholeFile refuses anything over 8 MB; the exe is around 3 MB, but be explicit about it
    FILE* f = fopen(path.c_str(), "rb");
    if(!f){ err = "cannot read the new exe"; return false; }
    data.resize((size_t)n);
    size_t got = fread(&data[0], 1, (size_t)n, f);
    fclose(f);
    data.resize(got);
  }
  bool isWinExe = path.size() > 4 && lower(path.substr(path.size() - 4)) == ".exe";
  if(isWinExe){
    if(data.size() < 0x100 || data[0] != 'M' || data[1] != 'Z'){ err = "the new exe is not a Windows program"; return false; }
    unsigned peOff = (unsigned)(unsigned char)data[0x3C] | ((unsigned)(unsigned char)data[0x3D] << 8) |
                     ((unsigned)(unsigned char)data[0x3E] << 16) | ((unsigned)(unsigned char)data[0x3F] << 24);
    if(peOff + 4 > data.size() || memcmp(data.data() + peOff, "PE\0\0", 4) != 0){ err = "the new exe has no PE header"; return false; }
  }
  std::string want = "MAZEBOUND-BUILD:v" + wantVersion + "-" + wantBuild;
  if(data.find(want) == std::string::npos){
    err = "the new exe is not the build we downloaded";
    return false;
  }
  return true;
}

static bool stagePackage(std::string& err){
  std::string txt;
  if(!readWholeFile(pathPkgTxt(), txt)){ err = "there is nothing staged"; return false; }
  std::string v, b;
  for(size_t i = 0; i < txt.size();){
    size_t e = txt.find('\n', i);
    if(e == std::string::npos) e = txt.size();
    std::string line = txt.substr(i, e - i);
    if(line.compare(0, 2, "v ") == 0) v = line.substr(2);
    else if(line.compare(0, 2, "b ") == 0) b = line.substr(2);
    i = e + 1;
  }
  // start from an empty stage every time: a half-unpacked old attempt must never be used
#ifdef _WIN32
  std::string cmd = "rmdir /s /q \"" + pathStage() + "\" >nul 2>&1";
#else
  std::string cmd = "rm -rf '" + pathStage() + "'";
#endif
  if(system(cmd.c_str()) != 0){ /* nothing there is fine */ }
  makeDirs(pathStage());
  if(!unpackTo(pathPkg(), pathStage(), err)) return false;
  // the package may carry the Windows name or a bare one; take whichever is there
  std::string exeInStage = pathStage() + "/" + exeName();
  if(!exists(exeInStage)){
    std::string alt = pathStage() + "/MAZEBOUND.exe";
    if(exists(alt)) exeInStage = alt;
    else { alt = pathStage() + "/MAZEBOUND"; if(exists(alt)) exeInStage = alt; }
  }
  if(!exists(exeInStage)){ err = "the package has no game exe in it"; return false; }
  if(!validateExe(exeInStage, v, b, err)) return false;
  logLine("staged %s (%s), the new exe passed the checks", pathPkg().c_str(), v.c_str());
  return true;
}

// ---------------------------------------------------------------- the helper pass
static bool copyFileTo(const std::string& from, const std::string& to){
  FILE* in = fopen(from.c_str(), "rb");
  if(!in) return false;
  FILE* out = fopen(to.c_str(), "wb");
  if(!out){ fclose(in); return false; }
  std::vector<char> buf(256 * 1024);
  size_t got;
  bool ok = true;
  while((got = fread(buf.data(), 1, buf.size(), in)) > 0){
    if(fwrite(buf.data(), 1, got, out) != got){ ok = false; break; }
  }
  fflush(out);
  fclose(out);
  fclose(in);
  return ok;
}

static bool moveFile(const std::string& from, const std::string& to){
#ifdef _WIN32
  return MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
  return rename(from.c_str(), to.c_str()) == 0;
#endif
}

static void waitForPid(int pid){
  if(pid <= 0) return;
#ifdef _WIN32
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
  if(h){
    WaitForSingleObject(h, 60000);
    CloseHandle(h);
    return;
  }
  Sleep(1500);
#else
  for(int i = 0; i < 600; i++){
    if(kill(pid, 0) != 0) return;
    struct timespec ts;
    ts.tv_sec = 0; ts.tv_nsec = 100 * 1000 * 1000;
    nanosleep(&ts, nullptr);
  }
#endif
}

static bool launchGame(){
  std::string exe = pathExe();
#ifdef _WIN32
  std::string cmd = "\"" + exe + "\"";
  STARTUPINFOA si;
  memset(&si, 0, sizeof si);
  si.cb = sizeof si;
  PROCESS_INFORMATION pi;
  memset(&pi, 0, sizeof pi);
  if(!CreateProcessA(exe.c_str(), (char*)cmd.c_str(), nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi)) return false;
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
#else
  // fork() cannot report an exec failure, so check the thing we are about to run first
  if(access(exe.c_str(), X_OK) != 0) return false;
  FILE* f = fopen(exe.c_str(), "rb");
  if(!f) return false;
  unsigned char m[4] = {0, 0, 0, 0};
  size_t got = fread(m, 1, 4, f);
  fclose(f);
  bool runnable = got == 4 && ((m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F') || m[0] == '#');
  if(!runnable) return false;
  pid_t p = fork();
  if(p == 0){
    if(chdir(g_dir.c_str()) != 0){ _exit(1); }
    execl(exe.c_str(), exe.c_str(), (char*)nullptr);
    _exit(1);
  }
  return p > 0;
#endif
}

// copy everything under stage/ except the exe into the game folder, one file at a time
static int copyStagedTree(const std::string& stage, const std::string& dir){
#ifdef _WIN32
  std::string cmd = "xcopy \"" + stage + "\\assets\" \"" + dir + "\\assets\" /E /Y /I /Q >nul 2>&1";
#else
  std::string cmd = "cp -a '" + stage + "/assets/.' '" + dir + "/assets/' 2>/dev/null";
#endif
  int rc = system(cmd.c_str());
  logLine("apply: asset copy exit %d", rc);
  return rc;
}

int runApply(const std::string& gameDir, int pid){
  g_dir = gameDir;
  makeDirs(dirUpdate());
  g_logPath = gameDir + "/update.log";
  logLine("apply: helper start for pid %d, dir %s", pid, gameDir.c_str());
  waitForPid(pid);
  logLine("apply: the old game has gone");

  std::string txt;
  readWholeFile(pathPkgTxt(), txt);
  std::string oldBuild = "unknown", newBuild = "unknown";
  for(size_t i = 0; i < txt.size();){
    size_t e = txt.find('\n', i);
    if(e == std::string::npos) e = txt.size();
    std::string line = txt.substr(i, e - i);
    if(line.compare(0, 2, "b ") == 0) newBuild = line.substr(2);
    i = e + 1;
  }
  oldBuild = std::string(kBuild);

  const std::string exe = pathExe();
  const std::string stageExe = pathStage() + "/" + exeName();
  const std::string backup = exe + ".backup-" + oldBuild;
  const std::string oldName = exe + ".old-" + oldBuild;
  const std::string fresh = exe + ".new";

  if(!exists(stageExe)){ logLine("apply: no staged exe, nothing to do"); launchGame(); return 1; }

  // 1. a plain copy of what is running now, never renamed and never in flight
  bool haveBackup = copyFileTo(exe, backup);
  logLine("apply: backup %s (%s)", backup.c_str(), haveBackup ? "copied" : "FAILED");
  if(!haveBackup && !exists(oldName)){
    logLine("apply: no backup and no old copy, refusing to touch anything");
    launchGame();
    return 1;
  }
  // 2. the new exe lands beside the old one first
  if(!copyFileTo(stageExe, fresh)){
    logLine("apply: cannot write the new exe");
    launchGame();
    return 1;
  }
  // 3. the old exe is renamed, never overwritten
  if(!moveFile(exe, oldName)){
    logLine("apply: cannot rename the running exe");
    remove(fresh.c_str());
    launchGame();
    return 1;
  }
  // 4. the new exe takes its place
#ifndef _WIN32
  { struct stat stt; if(stat(fresh.c_str(), &stt) == 0) chmod(fresh.c_str(), stt.st_mode | S_IXUSR | S_IXGRP | S_IXOTH); }
#endif
  if(!moveFile(fresh, exe)){
    logLine("apply: cannot put the new exe in place, restoring the old one");
    moveFile(oldName, exe);
    remove(fresh.c_str());
    launchGame();
    return 1;
  }
  logLine("apply: exe swapped to %s", newBuild.c_str());

  // 5. assets, only when the package carried them
  std::string stageAssets = pathStage() + "/assets";
  if(exists(stageAssets + "/font.ttf")){
    copyStagedTree(pathStage(), gameDir);
  } else {
    logLine("apply: exe-only package, assets left alone");
  }

  // 6. the marker the new build reads before it deletes the backups
  writeWholeFile(pathApplied(), "old " + oldBuild + "\nnew " + newBuild + "\n");

  // 7. tidy the stage, keep pkg.zip until the new build has started once
  std::string rm = "rm -rf \"" + pathStage() + "\"";
#ifndef _WIN32
  rm = "rm -rf '" + pathStage() + "'";
#endif
  if(system(rm.c_str()) != 0){ logLine("apply: could not remove the stage folder"); }

  logLine("apply: starting the new build");
  if(!launchGame()){
    logLine("apply: could not start the game, trying the old exe");
    if(exists(oldName)) moveFile(oldName, exe);
    launchGame();
    return 1;
  }
  logLine("apply: done");
  return 0;
}

// ---------------------------------------------------------------- the public side
void init(const std::string& gameDir){
  g_dir = gameDir;
  while(!g_dir.empty() && (g_dir.back() == '/' || g_dir.back() == '\\')) g_dir.pop_back();
  if(g_dir.empty()) g_dir = ".";
  makeDirs(dirUpdate());
  g_logPath = g_dir + "/update.log";
  std::string id;
  if(readWholeFile(g_dir + "/assets.id", id)){}
  else if(readWholeFile(g_dir + "/assets/assets.id", id)){}
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_assetsId = id;
    while(!g_assetsId.empty() && (g_assetsId.back() == '\n' || g_assetsId.back() == '\r' || g_assetsId.back() == ' ')) g_assetsId.pop_back();
  }
  logLine("init: dir %s, assets id '%s', this build v%s-%s", g_dir.c_str(), g_assetsId.c_str(), kVersion, kBuild);
  restoreStaged();
}

void startCheck(bool force){
  bool expect = false;
  if(!g_workerOn.compare_exchange_strong(expect, true)) return;
  std::thread(workerCheck, force).detach();
}

void startDownload(){
  bool expect = false;
  if(!g_workerOn.compare_exchange_strong(expect, true)) return;
  g_cancel = false;
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_state.phase = PH_DOWNLOADING;
    g_state.done = 0;
    g_state.total = g_offer.size;
    g_state.kbps = 0.0f;
    g_state.msg = "downloading";
  }
  std::thread(workerDownload).detach();
}

void cancelDownload(){ g_cancel = true; }

bool installNow(std::string& why){
  std::string err;
  if(!stagePackage(err)){ why = err; return false; }
  // the helper is this same exe, launched with the job to do
  std::string exe = pathExe();
#ifdef _WIN32
  std::string cmd = "\"" + exe + "\" --apply-update \"" + g_dir + "\" " + std::to_string((int)GetCurrentProcessId());
  STARTUPINFOA si;
  memset(&si, 0, sizeof si);
  si.cb = sizeof si;
  PROCESS_INFORMATION pi;
  memset(&pi, 0, sizeof pi);
  if(!CreateProcessA(exe.c_str(), (char*)cmd.c_str(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, g_dir.c_str(), &si, &pi)){
    why = "cannot start the update helper";
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
#else
  pid_t p = fork();
  if(p == 0){
    if(chdir(g_dir.c_str()) != 0) _exit(1);
    std::string pid = std::to_string((int)getpid());
    execl(exe.c_str(), exe.c_str(), "--apply-update", g_dir.c_str(), std::to_string((int)getppid()).c_str(), (char*)nullptr);
    _exit(1);
  }
  if(p < 0){ why = "cannot start the update helper"; return false; }
#endif
  logLine("install: helper started, this process will exit");
  return true;
}

void discardStaged(){
  remove(pathPkg().c_str());
  remove(pathPkgTxt().c_str());
  remove(pathPart().c_str());
  g_ready = false;
}

void tick(){
  static double started = 0.0;
  static bool cleaned = false;
  if(cleaned) return;
  if(started == 0.0) started = nowDouble();
  if(nowDouble() - started < 10.0) return;
  cleaned = true;
  if(!exists(pathApplied())) return;
  logLine("start: this build came up after an update, removing the backups");
  std::string applied;
  readWholeFile(pathApplied(), applied);
  std::string old = "old";
  size_t op = applied.find("old ");
  if(op != std::string::npos){ old = applied.substr(op + 4); while(!old.empty() && (old.back() == '\n' || old.back() == '\r')) old.pop_back(); }
  remove((pathExe() + ".old-" + old).c_str());
  remove((pathExe() + ".backup-" + old).c_str());
  remove(pathApplied().c_str());
  remove(pathPkg().c_str());
  remove(pathPkgTxt().c_str());
  logLine("start: backups for %s removed, update complete", old.c_str());
}

}  // namespace upd
