// WebSocket transport for MAZEBOUND: a server and a client, one thread, polled from the game loop.
//
// No TLS in here on purpose. Behind Cloudflare Tunnel the public side is wss:// and cloudflared
// forwards plain ws:// to 127.0.0.1, so the game only ever speaks plain WebSocket. Direct-IP play
// on a LAN is plain ws:// too.
//
// Everything is non-blocking: a socket that cannot take more bytes right now is left alone until
// the next frame, and an outbound queue that is full drops its oldest message instead of blocking
// the loop. That is what keeps a slow or stalled client from costing the host a frame.
#pragma once
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <chrono>

// On Windows the socket API is declared by hand, on purpose, exactly like src/crashlog.h does it:
// pulling in <winsock2.h> drags in <windows.h>, which defines near, far, IN, OUT, small and NEAR as
// macros, and the game uses every one of those as a variable name. These are the only calls and
// constants this file needs, and their ABI is stable.
#ifdef _WIN32
typedef unsigned long long net_sock;
static const net_sock NET_BAD = (net_sock)~(unsigned long long)0;
extern "C" {
  __declspec(dllimport) int __stdcall WSAStartup(unsigned short version, void* data);
  __declspec(dllimport) int __stdcall WSAGetLastError(void);
  __declspec(dllimport) net_sock __stdcall socket(int af, int type, int proto);
  __declspec(dllimport) int __stdcall closesocket(net_sock s);
  __declspec(dllimport) int __stdcall bind(net_sock s, const void* name, int namelen);
  __declspec(dllimport) int __stdcall listen(net_sock s, int backlog);
  __declspec(dllimport) net_sock __stdcall accept(net_sock s, void* addr, int* addrlen);
  __declspec(dllimport) int __stdcall connect(net_sock s, const void* name, int namelen);
  __declspec(dllimport) int __stdcall send(net_sock s, const char* buf, int len, int flags);
  __declspec(dllimport) int __stdcall recv(net_sock s, char* buf, int len, int flags);
  __declspec(dllimport) int __stdcall setsockopt(net_sock s, int level, int name, const char* val, int len);
  __declspec(dllimport) int __stdcall getsockopt(net_sock s, int level, int name, char* val, int* len);
  __declspec(dllimport) int __stdcall ioctlsocket(net_sock s, long cmd, unsigned long* argp);
  __declspec(dllimport) int __stdcall getsockname(net_sock s, void* name, int* namelen);
  struct NetTimeval { long sec; long usec; };
  struct NetFdSet { unsigned int count; net_sock socks[64]; };
  __declspec(dllimport) int __stdcall select(int nfds, NetFdSet* rd, NetFdSet* wr, NetFdSet* ex, const NetTimeval* tv);
}
#define NET_AF_INET 2
#define NET_SOCK_STREAM 1
#define NET_IPPROTO_TCP 6
#define NET_SOL_SOCKET 0xffff
#define NET_SO_REUSEADDR 4
#define NET_SO_SNDBUF 0x1001
#define NET_SO_ERROR 0x1007
#define NET_TCP_NODELAY 1
#define NET_FIONBIO 0x8004667Eu
#define NET_INADDR_ANY 0u
static inline void netCloseSock(net_sock s){ if(s != NET_BAD) closesocket(s); }
static inline bool netWouldBlock(){
  int e = WSAGetLastError();
  return e == 10035 || e == 10036 || e == 10022;      // WSAEWOULDBLOCK, WSAEINPROGRESS, WSAEINVAL
}
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <fcntl.h>
  #include <errno.h>
typedef int net_sock;
static const net_sock NET_BAD = -1;
#define NET_AF_INET AF_INET
#define NET_SOCK_STREAM SOCK_STREAM
#define NET_IPPROTO_TCP IPPROTO_TCP
#define NET_SOL_SOCKET SOL_SOCKET
#define NET_SO_REUSEADDR SO_REUSEADDR
#define NET_SO_SNDBUF SO_SNDBUF
#define NET_SO_ERROR SO_ERROR
#define NET_TCP_NODELAY TCP_NODELAY
#define NET_FIONBIO FIONBIO
#define NET_INADDR_ANY INADDR_ANY
static inline void netCloseSock(net_sock s){ if(s >= 0) ::close(s); }
static inline bool netWouldBlock(){ return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS; }
#endif

// one IPv4 address in the layout sockaddr_in uses, so no header types are needed
struct NetAddr { unsigned short family; unsigned short port; unsigned int addr; char zero[8]; };
#ifdef _WIN32
  #define NET_CAST_ADDR(a) ((const void*)(a))
  #define NET_CAST_ADDR_MUT(a) ((void*)(a))
#else
  #define NET_CAST_ADDR(a) ((const sockaddr*)(a))
  #define NET_CAST_ADDR_MUT(a) ((sockaddr*)(a))
#endif

static inline unsigned short netSwap16(unsigned short v){ return (unsigned short)((v >> 8) | (v << 8)); }

// "a.b.c.d" in host order, or 0 for anything unparseable
static unsigned int netParseIp(const char* s){
  unsigned int parts[4] = { 0, 0, 0, 0 };
  int n = 0;
  const char* p = s;
  while(*p && n < 4){
    unsigned int v = 0;
    int digits = 0;
    while(*p >= '0' && *p <= '9'){ v = v * 10u + (unsigned int)(*p - '0'); p++; digits++; }
    if(!digits) return 0;
    parts[n++] = v;
    if(*p == '.'){ p++; continue; }
    break;
  }
  if(n != 4) return 0;
  for(int i = 0; i < 4; i++) if(parts[i] > 255u) return 0;
  return (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
}

static void netFillAddr(NetAddr& a, unsigned int ipHostOrder, int port){
  std::memset(&a, 0, sizeof a);
  a.family = (unsigned short)NET_AF_INET;
  a.port = netSwap16((unsigned short)port);
  unsigned int h = ipHostOrder;
  a.addr = ((h & 0xFFu) << 24) | ((h & 0xFF00u) << 8) | ((h >> 8) & 0xFF00u) | ((h >> 24) & 0xFFu);   // to network order
}

static inline double netNow(){
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static bool netInit(){
  static bool done = false;
  if(done) return true;
#ifdef _WIN32
  char wsa[512];                                   // WSADATA, 398 bytes, declared by hand
  std::memset(wsa, 0, sizeof wsa);
  if(WSAStartup((unsigned short)0x0202, wsa) != 0) return false;
#endif
  done = true;
  return true;
}

// ---------------------------------------------------------------- SHA-1 (RFC 6455 handshake)
struct NetSha1 {
  uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
  static uint32_t rol(uint32_t v, int b){ return (v << b) | (v >> (32 - b)); }
  void block(const unsigned char* p){
    uint32_t w[80];
    for(int i = 0; i < 16; i++)
      w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for(int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for(int i = 0; i < 80; i++){
      uint32_t f, k;
      if(i < 20){ f = (b & c) | ((~b) & d); k = 0x5A827999u; }
      else if(i < 40){ f = b ^ c ^ d; k = 0x6ED9EBA1u; }
      else if(i < 60){ f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  void digest(const void* data, size_t n, unsigned char out[20]){
    const unsigned char* p = (const unsigned char*)data;
    size_t full = n / 64;
    for(size_t i = 0; i < full; i++) block(p + i * 64);
    unsigned char tail[128];
    size_t rest = n - full * 64;
    std::memcpy(tail, p + full * 64, rest);
    tail[rest] = 0x80;
    size_t padLen = (rest + 1 + 8 <= 64) ? 64 : 128;
    std::memset(tail + rest + 1, 0, padLen - rest - 1 - 8);
    uint64_t bits = (uint64_t)n * 8u;
    for(int i = 0; i < 8; i++) tail[padLen - 1 - i] = (unsigned char)(bits >> (i * 8));
    for(size_t i = 0; i < padLen; i += 64) block(tail + i);
    for(int i = 0; i < 5; i++){
      out[i * 4] = (unsigned char)(h[i] >> 24);
      out[i * 4 + 1] = (unsigned char)(h[i] >> 16);
      out[i * 4 + 2] = (unsigned char)(h[i] >> 8);
      out[i * 4 + 3] = (unsigned char)h[i];
    }
  }
};

static std::string netBase64(const unsigned char* p, size_t n){
  static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  o.reserve((n + 2) / 3 * 4);
  size_t i = 0;
  for(; i + 2 < n; i += 3){
    uint32_t v = ((uint32_t)p[i] << 16) | ((uint32_t)p[i + 1] << 8) | p[i + 2];
    o.push_back(T[(v >> 18) & 63]); o.push_back(T[(v >> 12) & 63]);
    o.push_back(T[(v >> 6) & 63]); o.push_back(T[v & 63]);
  }
  if(i + 1 == n){
    uint32_t v = (uint32_t)p[i] << 16;
    o.push_back(T[(v >> 18) & 63]); o.push_back(T[(v >> 12) & 63]); o += "==";
  } else if(i + 2 == n){
    uint32_t v = ((uint32_t)p[i] << 16) | ((uint32_t)p[i + 1] << 8);
    o.push_back(T[(v >> 18) & 63]); o.push_back(T[(v >> 12) & 63]); o.push_back(T[(v >> 6) & 63]); o += "=";
  }
  return o;
}

// the Accept value the server must echo: base64(sha1(key + GUID))
static std::string netAcceptKey(const std::string& key){
  const char* GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  std::string k = key + GUID;
  unsigned char d[20];
  NetSha1 s; s.digest(k.data(), k.size(), d);
  return netBase64(d, 20);
}

// ---------------------------------------------------------------- framing
// one message out: a single binary frame, masked when a client sends it
static void netEncode(std::vector<unsigned char>& out, const void* p, size_t n, int opcode, bool mask){
  out.push_back((unsigned char)(0x80 | (opcode & 0x0f)));
  unsigned char mb = mask ? 0x80 : 0x00;
  if(n < 126) out.push_back((unsigned char)(mb | n));
  else if(n < 65536){
    out.push_back((unsigned char)(mb | 126));
    out.push_back((unsigned char)(n >> 8)); out.push_back((unsigned char)(n & 255));
  } else {
    out.push_back((unsigned char)(mb | 127));
    for(int i = 7; i >= 0; i--) out.push_back((unsigned char)((uint64_t)n >> (i * 8)));
  }
  const unsigned char* s = (const unsigned char*)p;
  if(mask){
    unsigned char k[4];
    for(int i = 0; i < 4; i++) k[i] = (unsigned char)(rand() & 255);
    out.insert(out.end(), k, k + 4);
    size_t base = out.size();
    out.resize(base + n);
    for(size_t i = 0; i < n; i++) out[base + i] = (unsigned char)(s[i] ^ k[i & 3]);
  } else {
    out.insert(out.end(), s, s + n);
  }
}

struct NetFrame { int opcode = 0; bool fin = true; std::vector<unsigned char> payload; };

// parse one frame off the front of b. >0 bytes consumed, 0 = need more, -1 = protocol error
static int netParseFrame(std::vector<unsigned char>& b, NetFrame& f){
  if(b.size() < 2) return 0;
  int op = b[0] & 0x0f;
  bool fin = (b[0] & 0x80) != 0;
  bool masked = (b[1] & 0x80) != 0;
  uint64_t len = (uint64_t)(b[1] & 0x7f);
  size_t off = 2;
  if(len == 126){
    if(b.size() < 4) return 0;
    len = ((uint64_t)b[2] << 8) | (uint64_t)b[3];
    off = 4;
  } else if(len == 127){
    if(b.size() < 10) return 0;
    len = 0;
    for(int i = 0; i < 8; i++) len = (len << 8) | (uint64_t)b[2 + i];
    off = 10;
  }
  unsigned char key[4] = { 0, 0, 0, 0 };
  if(masked){
    if(b.size() < off + 4) return 0;
    std::memcpy(key, &b[off], 4);
    off += 4;
  }
  if(len > 4u * 1024u * 1024u) return -1;              // nothing the game sends is this big
  if(b.size() < off + (size_t)len) return 0;
  f.opcode = op;
  f.fin = fin;
  f.payload.assign(b.begin() + (long)off, b.begin() + (long)(off + (size_t)len));
  if(masked) for(size_t i = 0; i < f.payload.size(); i++) f.payload[i] = (unsigned char)(f.payload[i] ^ key[i & 3]);
  return (int)(off + (size_t)len);
}

static bool netSetNonBlocking(net_sock s){
#ifdef _WIN32
  unsigned long on = 1;
  return ioctlsocket(s, NET_FIONBIO, &on) == 0;
#else
  int fl = fcntl(s, F_GETFL, 0);
  if(fl < 0) return false;
  return fcntl(s, F_SETFL, fl | O_NONBLOCK) == 0;
#endif
}

// is the socket writable right now, and did it fail? used for the non-blocking connect
static bool netWritable(net_sock fd, bool& failed){
  failed = false;
#ifdef _WIN32
  NetFdSet wf, ef;
  wf.count = 1; wf.socks[0] = fd;
  ef.count = 1; ef.socks[0] = fd;
  NetTimeval tv; tv.sec = 0; tv.usec = 0;
  int r = select(0, nullptr, &wf, &ef, &tv);
  if(r <= 0) return false;
  failed = ef.count > 0;
  return true;
#else
  fd_set wf, ef;
  FD_ZERO(&wf); FD_ZERO(&ef);
  FD_SET(fd, &wf); FD_SET(fd, &ef);
  timeval tv; tv.tv_sec = 0; tv.tv_usec = 0;
  int r = select(fd + 1, nullptr, &wf, &ef, &tv);
  if(r <= 0) return false;
  failed = FD_ISSET(fd, &ef);
  return true;
#endif
}

// is the socket readable within this many microseconds? used to wait for the rest of a refusal
static bool netReadable(net_sock fd, long usec){
#ifdef _WIN32
  NetFdSet rf; rf.count = 1; rf.socks[0] = fd;
  NetTimeval tv; tv.sec = 0; tv.usec = usec;
  int r = select(0, &rf, nullptr, nullptr, &tv);
  return r > 0 && rf.count > 0;
#else
  fd_set rf; FD_ZERO(&rf); FD_SET(fd, &rf);
  timeval tv; tv.tv_sec = 0; tv.tv_usec = usec;
  int r = select(fd + 1, &rf, nullptr, nullptr, &tv);
  return r > 0 && FD_ISSET(fd, &rf);
#endif
}

static void netSetNoDelay(net_sock s){
  int on = 1;
  setsockopt(s, NET_IPPROTO_TCP, NET_TCP_NODELAY, (const char*)&on, sizeof on);
}

// ---------------------------------------------------------------- server-side log
// HTTP header names are case-insensitive and a proxy is free to lower-case them (HTTP/2 requires it),
// so matching the exact case can reject a request that our own client sends correctly. That is the
// difference between the request the game sends and the request cloudflared forwards.
static std::string netLower(std::string s){
  for(size_t i = 0; i < s.size(); i++){ char c = s[i]; if(c >= 'A' && c <= 'Z') s[i] = (char)(c - 'A' + 'a'); }
  return s;
}
static size_t netFindCI(const std::string& hay, const char* needleLower){ return netLower(hay).find(needleLower); }

// anything that would break the one-line log format becomes visible instead of raw
static std::string netShow(const std::string& v, size_t maxLen){
  std::string o;
  for(size_t i = 0; i < v.size() && i < maxLen; i++){
    char c = v[i];
    if(c == '\r'){ o += "\\r"; continue; }
    if(c == '\n'){ o += "\\n"; continue; }
    if(c == '"'){ o += "'"; continue; }
    if((unsigned char)c < 32 || (unsigned char)c > 126){ o += '?'; continue; }
    o += c;
  }
  return o;
}

// the game's own log: the file on Android, stderr on a desktop. Declared here so a network line
// lands where every other line lands, which is the only place a phone log can be read from.
void mazeGameLog(const char* fmt, ...);

// the client side, same idea: stderr and clientlog.txt, so the join attempt leaves a trail too
static void netCliLog(const char* fmt, ...){
  char line[1024];
  va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
  fprintf(stderr, "NET %s\n", line);
  mazeGameLog("net: %s", line);
  FILE* f = fopen("clientlog.txt", "a");
  if(f){ fprintf(f, "NET %s\n", line); fclose(f); }
}

// first bytes of a buffer, as hex, for the "not a complete frame yet" line
static std::string netHex(const std::vector<unsigned char>& v, size_t maxLen){
  static const char* d = "0123456789abcdef";
  std::string o;
  for(size_t i = 0; i < v.size() && i < maxLen; i++){ o += d[v[i] >> 4]; o += d[v[i] & 15]; o += ' '; }
  return o;
}

// the host has no console when tunnel.bat starts it, so its side of the story goes to a file too
static void netSrvLog(const char* fmt, ...){
  char line[2048];
  va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
  fprintf(stderr, "SRV %s\n", line);
  mazeGameLog("srv: %s", line);
  FILE* f = fopen("hostlog.txt", "a");
  if(f){ fprintf(f, "SRV %s\n", line); fclose(f); }
}

// ---------------------------------------------------------------- server
struct NetServer {
  static const int MAX_CLIENTS = 4;         // the MVP is two, the ceiling is four
  static const size_t MAX_QUEUE = 64;       // outbound messages per client before the oldest goes
  static const size_t MAX_INBOX = 64;       // inbound messages waiting for the game

  struct Conn {
    net_sock fd = NET_BAD;
    int id = 0;
    bool hs = false, dead = false;
    std::string req;                        // handshake bytes until the upgrade is complete
    std::vector<unsigned char> in;          // raw bytes waiting to be parsed
    std::vector<unsigned char> frag;        // a message split over several frames
    int fragOp = 0;
    std::vector<std::vector<unsigned char>> outq;   // encoded frames waiting to go out
    size_t outOff = 0;                              // how far into outq[0] we already sent
    std::vector<std::vector<unsigned char>> inbox;  // complete messages for the game to drain
    unsigned long long rxBytes = 0, txBytes = 0, droppedOut = 0, droppedIn = 0;
    double connectedAt = 0;
    std::string peer = "-";
    // diagnostics: what arrived, when, and why the connection ended
    int readCount = 0, framesSeen = 0, sentMsgs = 0;
    bool answered = false;                  // did we ever send the 101 back?
    std::string headSeen;                   // the first 400 bytes of the request, for the close line
    std::string closeReason = "unknown";
  };

  net_sock lfd = NET_BAD;
  int port = 0;
  std::vector<Conn> conns;
  int nextId = 1;
  // stats the game prints
  double lastPollMs = 0.0, worstPollMs = 0.0;
  unsigned long long accepted = 0, dropped = 0;

  bool listen(int p, bool anyInterface = false){
    if(!netInit()) return false;
    closeAll();
    lfd = socket(NET_AF_INET, NET_SOCK_STREAM, 0);
    if(lfd == NET_BAD) return false;
    int on = 1;
    setsockopt(lfd, NET_SOL_SOCKET, NET_SO_REUSEADDR, (const char*)&on, sizeof on);
    NetAddr a;
    // cloudflared connects over loopback; anyInterface is for the two-machine test
    netFillAddr(a, anyInterface ? NET_INADDR_ANY : 0x7F000001u, p);
    if(bind(lfd, NET_CAST_ADDR(&a), (int)sizeof a) != 0){ netCloseSock(lfd); lfd = NET_BAD; netSrvLog("listen port=%d FAILED to bind", p); return false; }
    if(::listen(lfd, 8) != 0){ netCloseSock(lfd); lfd = NET_BAD; netSrvLog("listen port=%d FAILED to listen", p); return false; }
    if(!netSetNonBlocking(lfd)){ netCloseSock(lfd); lfd = NET_BAD; netSrvLog("listen port=%d FAILED to set non-blocking", p); return false; }
    port = p;
    netSrvLog("listen port=%d bound to %s", p, anyInterface ? "0.0.0.0 (every interface)" : "127.0.0.1 (loopback only)");
    return true;
  }

  bool listening() const { return lfd != NET_BAD; }
  int clientCount() const {
    int n = 0;
    for(const auto& c : conns) if(!c.dead && c.hs) n++;
    return n;
  }

  void closeAll(){
    for(auto& c : conns) netCloseSock(c.fd);
    conns.clear();
    netCloseSock(lfd);
    lfd = NET_BAD;
  }

  // queue one binary message for client idx; drops the oldest if the queue is full
  bool send(int idx, const void* p, size_t n){
    if(idx < 0 || idx >= (int)conns.size()) return false;
    Conn& c = conns[idx];
    if(c.dead || !c.hs) return false;
    if(c.outq.size() >= MAX_QUEUE){
      // a client that is not draining: throw away the oldest snapshot, never block the loop
      c.outq.erase(c.outq.begin());
      if(c.outOff > 0 && !c.outq.empty()) c.outOff = 0;
      c.droppedOut++;
      dropped++;
    }
    std::vector<unsigned char> f;
    netEncode(f, p, n, 0x2, false);
    c.outq.push_back(std::move(f));
    if(c.sentMsgs < 12) netSrvLog("queue id=%d msg=%d bytes=%d firstByte=%d", c.id, c.sentMsgs + 1, (int)n, n ? ((const unsigned char*)p)[0] : -1);
    c.sentMsgs++;
    return true;
  }

  void kick(int idx){
    if(idx < 0 || idx >= (int)conns.size()) return;
    netCloseSock(conns[idx].fd);
    conns[idx].dead = true;
    conns[idx].closeReason = "kicked by the game";
  }

  // one pass per frame: accept, read, parse, flush
  double lastPollAt = 0.0;                  // when the previous poll ran, for the stall check

  void poll(){
    double t0 = netNow();
    // a connection that arrives while the loop is stalled waits for the next frame. If that stall is
    // long enough for cloudflared to give up, this line is the only place it shows.
    if(lastPollAt > 0.0){
      double gap = (t0 - lastPollAt) * 1000.0;
      if(gap > 250.0) netSrvLog("poll gap=%.1fms at=%.2fs (the host loop stalled; anything arriving in it waited this long)", gap, t0);
    }
    lastPollAt = t0;
    if(lfd == NET_BAD) return;
    // accept everything waiting
    for(;;){
      NetAddr ra;
      int rl = (int)sizeof ra;
#ifdef _WIN32
      net_sock s = accept(lfd, &ra, &rl);
#else
      net_sock s = accept(lfd, NET_CAST_ADDR_MUT(&ra), (socklen_t*)&rl);
#endif
      if(s == NET_BAD) break;
      if((int)conns.size() >= MAX_CLIENTS){ netCloseSock(s); netSrvLog("accept refused: MAX_CLIENTS=%d already open", MAX_CLIENTS); continue; }
      if(!netSetNonBlocking(s)){ netCloseSock(s); netSrvLog("accept failed: could not set the socket non-blocking"); continue; }
      netSetNoDelay(s);
      Conn c;
      c.fd = s;
      c.id = nextId++;
      c.connectedAt = netNow();
      unsigned char* b = (unsigned char*)&ra.addr;      // network order bytes are already a.b.c.d
      char ip[32];
      snprintf(ip, sizeof ip, "%u.%u.%u.%u", (unsigned)b[0], (unsigned)b[1], (unsigned)b[2], (unsigned)b[3]);
      c.peer = std::string(ip) + ":" + std::to_string((int)netSwap16(ra.port));
      netSrvLog("accept id=%d peer=%s open=%d at=%.2fs", c.id, c.peer.c_str(), (int)conns.size() + 1, c.connectedAt);
      conns.push_back(std::move(c));
      accepted++;
    }
    // service each connection
    unsigned char buf[4096];
    for(auto& c : conns){
      if(c.dead) continue;
      // read
      for(;;){
        int n = (int)recv(c.fd, (char*)buf, sizeof buf, 0);
        if(n > 0){
          c.rxBytes += (unsigned long long)n;
          if(!c.hs) c.req.append((const char*)buf, (size_t)n);
          else c.in.insert(c.in.end(), buf, buf + n);
          // every read of the handshake, and the first read after it: enough to see a split request,
          // a late request, or a request shaped differently from the one our own client sends
          if(c.readCount == 0 || !c.hs){
            if(c.headSeen.empty()) c.headSeen = c.req.substr(0, 400);
            netSrvLog("read id=%d n=%d after=%.1fms hs=%d reqSoFar=%d bytes=\"%s\"",
                      c.id, n, (netNow() - c.connectedAt) * 1000.0, (int)c.hs, (int)c.req.size(),
                      netShow(std::string((const char*)buf, (size_t)(n < 240 ? n : 240)), 240).c_str());
          }
          c.readCount++;
          if(n < (int)sizeof buf) break;                 // drained for now
          continue;
        }
        if(n == 0){ c.dead = true; c.closeReason = "peer closed (recv returned 0)"; break; }
        if(!netWouldBlock()){ c.dead = true; c.closeReason = "recv error"; }
        break;
      }
      if(c.dead) continue;
      // handshake
      if(!c.hs){
        size_t end = c.req.find("\r\n\r\n");
        if(end == std::string::npos){
          if(c.req.size() > 8192){ c.dead = true; c.closeReason = "request over 8192 bytes without a blank line"; }
          continue;
        }
        std::string key;
        size_t kp = netFindCI(c.req, "sec-websocket-key:");     // proxies may lower-case header names
        if(kp != std::string::npos){
          size_t s0 = kp + 18;
          while(s0 < c.req.size() && (c.req[s0] == ' ' || c.req[s0] == '\t')) s0++;
          size_t e0 = c.req.find("\r\n", s0);
          if(e0 != std::string::npos) key = c.req.substr(s0, e0 - s0);
        }
        if(key.empty() || netFindCI(c.req, "upgrade:") == std::string::npos){
          c.dead = true;
          c.closeReason = key.empty() ? "no sec-websocket-key header" : "no upgrade header";
          continue;
        }
        std::string resp =
          "HTTP/1.1 101 Switching Protocols\r\n"
          "Upgrade: websocket\r\n"
          "Connection: Upgrade\r\n"
          "Sec-WebSocket-Accept: " + netAcceptKey(key) + "\r\n\r\n";
        // a 101 reply is HTTP, not a frame: queue the raw bytes
        std::vector<unsigned char> f;
        f.insert(f.end(), resp.begin(), resp.end());
        c.outq.push_back(std::move(f));
        // anything after the blank line in the same read is the first frame, not more request:
        // dropping it is how a client's hello could vanish before the host ever saw it
        std::string rest = c.req.substr(end + 4);
        c.req.clear();
        if(!rest.empty()){
          c.in.insert(c.in.end(), rest.begin(), rest.end());
          netSrvLog("handshake id=%d had %d frame bytes behind it, kept them: %s", c.id, (int)rest.size(), netHex(c.in, 16).c_str());
        }
        c.hs = true;
        c.answered = true;
        netSrvLog("answered id=%d 101 after=%.1fms", c.id, (netNow() - c.connectedAt) * 1000.0);
        continue;
      }
      // frames
      int guard = 0;
      for(;;){
        NetFrame fr;
        int maskedPeek = c.in.size() > 1 ? ((c.in[1] & 0x80) != 0) : -1;
        int used = netParseFrame(c.in, fr);
        if(used < 0){
          c.dead = true; c.closeReason = "bad frame";
          netSrvLog("bad frame id=%d in=%d head=%s", c.id, (int)c.in.size(), netHex(c.in, 16).c_str());
          break;
        }
        if(used == 0){
          if(c.in.size() > 0 && (c.framesSeen < 40 || c.framesSeen % 200 == 0))
            netSrvLog("wait id=%d frames=%d in=%d bytes head=%s (no complete frame yet)", c.id, c.framesSeen, (int)c.in.size(), netHex(c.in, 12).c_str());
          break;
        }
        if(c.framesSeen < 40 || c.framesSeen % 200 == 0)
          netSrvLog("frame id=%d #%d op=%d len=%d fin=%d masked=%d used=%d in=%d",
                    c.id, c.framesSeen + 1, fr.opcode, (int)fr.payload.size(), (int)fr.fin, maskedPeek, used, (int)c.in.size());
        c.framesSeen++;
        c.in.erase(c.in.begin(), c.in.begin() + used);
        if(fr.opcode == 0x8){ c.dead = true; c.closeReason = "client sent a close frame"; break; }
        if(fr.opcode == 0x9){                                       // ping -> pong
          std::vector<unsigned char> f;
          netEncode(f, fr.payload.data(), fr.payload.size(), 0xA, false);
          c.outq.push_back(std::move(f));
          continue;
        }
        if(fr.opcode == 0xA) continue;                              // pong
        if(fr.opcode == 0x0){                                       // continuation
          c.frag.insert(c.frag.end(), fr.payload.begin(), fr.payload.end());
        } else {
          c.frag.assign(fr.payload.begin(), fr.payload.end());
          c.fragOp = fr.opcode;
        }
        if(fr.fin){
          if(c.inbox.size() >= MAX_INBOX){
            c.inbox.erase(c.inbox.begin());                         // a flooding client loses its oldest
            c.droppedIn++;
          }
          c.inbox.push_back(std::move(c.frag));
          c.frag.clear();
          c.fragOp = 0;
        }
        if(++guard > 256) break;                                    // never spend a frame parsing
      }
      if(c.dead) continue;
      // flush what we can, leave the rest for the next frame
      while(!c.outq.empty()){
        std::vector<unsigned char>& m = c.outq.front();
        size_t left = m.size() - c.outOff;
        int n = (int)::send(c.fd, (const char*)m.data() + c.outOff, (int)left, 0);
        if(n > 0){
          c.txBytes += (unsigned long long)n;
          c.outOff += (size_t)n;
          if(c.outOff >= m.size()){ c.outq.erase(c.outq.begin()); c.outOff = 0; }
          continue;
        }
        if(n == 0) break;
        if(!netWouldBlock()){
          c.dead = true; c.closeReason = "send failed";
          netSrvLog("send failed id=%d after=%llu bytes queued=%d", c.id, c.txBytes, (int)c.outq.size());
        }
        break;
      }
    }
    // sweep the dead
    for(size_t i = conns.size(); i-- > 0;){
      if(conns[i].dead){
        Conn& c = conns[i];
        netSrvLog("close id=%d reason=%s answered=%d after=%.1fms reads=%d frames=%d rx=%llu tx=%llu msgsQueued=%d",
                  c.id, c.closeReason.c_str(), (int)c.answered, (netNow() - c.connectedAt) * 1000.0,
                  c.readCount, c.framesSeen, c.rxBytes, c.txBytes, c.sentMsgs);
        if(!c.answered)
          netSrvLog("closed-unanswered id=%d peer=%s after=%.1fms the request was \"%s\"",
                    c.id, c.peer.c_str(), (netNow() - c.connectedAt) * 1000.0,
                    netShow(c.headSeen, 400).c_str());
        netCloseSock(c.fd);
        conns.erase(conns.begin() + (long)i);
      }
    }
    lastPollMs = (netNow() - t0) * 1000.0;
    if(lastPollMs > worstPollMs) worstPollMs = lastPollMs;
  }
};

// ---------------------------------------------------------------- TLS (wss://) and DNS
// Internet play goes through a Cloudflare tunnel, whose public side is https only, so the client has to
// speak TLS. mbedTLS is vendored in third_party/mbedtls and the CA list is compiled into the exe
// (third_party/ca_bundle.h), so the game stays one self-contained file. Certificate and hostname
// verification are always on. LAN play stays plain ws:// and never enters this code.
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"
#include "ca_bundle.h"

#ifdef _WIN32
// getaddrinfo/ADDRINFOA declared by hand, same reason as the rest of this file: windows.h would break game.cpp
struct net_addr_info {
  int ai_flags, ai_family, ai_socktype, ai_protocol;
  size_t ai_addrlen; char* ai_canonname; NetAddr* ai_addr; struct net_addr_info* ai_next;
};
extern "C" __declspec(dllimport) int __stdcall getaddrinfo(const char*, const char*, const net_addr_info*, net_addr_info**);
extern "C" __declspec(dllimport) void __stdcall freeaddrinfo(net_addr_info*);
#else
#include <netdb.h>
typedef struct addrinfo net_addr_info;
#endif

// a name or an address in host order; a bare "a.b.c.d" never touches DNS
static bool netResolve(const char* host, unsigned int& ipHostOrder){
  unsigned int ip = netParseIp(host);
  if(ip){ ipHostOrder = ip; return true; }
  net_addr_info hints;
  std::memset(&hints, 0, sizeof hints);
  hints.ai_family = NET_AF_INET;
  hints.ai_socktype = NET_SOCK_STREAM;
  net_addr_info* res = nullptr;
  if(getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return false;
  bool ok = false;
  if(res->ai_addr && res->ai_addrlen >= sizeof(NetAddr)){
    NetAddr na;                                                        // same layout as sockaddr_in
    std::memcpy(&na, res->ai_addr, sizeof na);
    const unsigned char* b = (const unsigned char*)&na.addr;           // network order bytes
    ipHostOrder = ((unsigned int)b[0] << 24) | ((unsigned int)b[1] << 16) | ((unsigned int)b[2] << 8) | b[3];
    ok = ipHostOrder != 0;
  }
  freeaddrinfo(res);
  return ok;
}

struct NetUrl { bool tls; std::string host, path; int port; };

// "wss://host[:port][/path]", "ws://host:port", or a bare "host:port" (what join.bat hands over)
static bool netParseUrl(const char* in, NetUrl& u){
  std::string s(in ? in : "");
  u.tls = false; u.port = 0; u.path = "/";
  if(s.rfind("wss://", 0) == 0){ u.tls = true; s = s.substr(6); }
  else if(s.rfind("ws://", 0) == 0){ s = s.substr(5); }
  else if(s.rfind("https://", 0) == 0){ u.tls = true; s = s.substr(8); }
  else if(s.rfind("http://", 0) == 0){ s = s.substr(7); }
  size_t slash = s.find('/');
  if(slash != std::string::npos){ u.path = s.substr(slash); s = s.substr(0, slash); }
  if(s.empty()) return false;
  size_t colon = s.find(':');
  if(colon != std::string::npos){
    u.host = s.substr(0, colon);
    int p = std::atoi(s.c_str() + colon + 1);
    u.port = p;
  } else u.host = s;
  if(u.port <= 0) u.port = u.tls ? 443 : 80;
  return !u.host.empty() && u.port > 0 && u.port < 65536;
}

// ---------------------------------------------------------------- client
struct NetClient {
  net_sock fd = NET_BAD;
  bool connecting = false, hs = false, open = false, failed = false;
  std::string req, resp;
  std::vector<unsigned char> in, frag;
  std::vector<std::vector<unsigned char>> inbox;
  std::vector<unsigned char> outq;
  size_t outOff = 0;
  std::string status = "idle";
  // why the last link ended, kept even after close() so a failure is never reported as plain "closed"
  std::string failReason, reqHead, respHead;
  std::string firstDiag;                 // the first failure of this process, kept across retries
  int httpCode = 0;
  // which kind of failure this was, so the verdict can say what to do next:
  // "resolve" (DNS), "connect" (nothing listening / unreachable), "refused" (the edge said no),
  // "noreply" (the tunnel was open but the game never answered)
  std::string failKind, lastKind;
  // a freshly created quick-tunnel name can take a few seconds to appear in DNS, so resolving is a
  // retry loop rather than one attempt
  std::string pendHost, pendPath;
  int pendPort = 0;
  bool pendTls = false, resolving = false;
  double resolveStart = 0.0, nextResolveAt = 0.0;
  int resolveTries = 0;
  double rttMs = 0.0;
  unsigned long long rxBytes = 0, txBytes = 0;

  // TLS state: allocated only for a wss:// URL, untouched by LAN play
  bool tls = false, tlsReady = false, tlsAlloc = false;
  std::string tlsName;
  std::string tlsInfo;              // "TLSv1.3 TLS1-3-..." once the handshake is done, empty for plain ws
  std::string extraCaFile;          // test-only: an extra CA file for the local TLS harness
  std::string hsOut;
  size_t hsOff = 0;
  mbedtls_ssl_context ssl; mbedtls_ssl_config conf;
  mbedtls_entropy_context ent; mbedtls_ctr_drbg_context drbg; mbedtls_x509_crt ca;

  static int bioSend(void* ctx, const unsigned char* b, size_t n){
    net_sock s = *(net_sock*)ctx;
    int r = (int)::send(s, (const char*)b, (int)n, 0);
    if(r > 0) return r;
    if(r == 0) return MBEDTLS_ERR_NET_SEND_FAILED;
    return netWouldBlock() ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
  }
  static int bioRecv(void* ctx, unsigned char* b, size_t n){
    net_sock s = *(net_sock*)ctx;
    int r = (int)recv(s, (char*)b, (int)n, 0);
    if(r > 0) return r;
    if(r == 0) return MBEDTLS_ERR_NET_CONN_RESET;
    return netWouldBlock() ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
  }
  static std::string tlsError(int r){
    char e[192];
    mbedtls_strerror(r, e, sizeof e);
    return std::string(e);
  }

  bool tlsStart(){
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf); mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg); mbedtls_x509_crt_init(&ca);
    tlsAlloc = true;
    if(mbedtls_x509_crt_parse(&ca, (const unsigned char*)kCaBundlePem, sizeof kCaBundlePem) != 0){ status = "bad ca list"; return false; }
    if(!extraCaFile.empty() && mbedtls_x509_crt_parse_file(&ca, extraCaFile.c_str()) != 0){ status = "bad extra ca"; return false; }
    const char* pers = "mazebound";
    if(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)pers, std::strlen(pers)) != 0){ status = "rng failed"; return false; }
    if(mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0){ status = "tls config failed"; return false; }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);      // never turned off
    mbedtls_ssl_conf_ca_chain(&conf, &ca, nullptr);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    if(mbedtls_ssl_setup(&ssl, &conf) != 0){ status = "tls setup failed"; return false; }
    mbedtls_ssl_set_hostname(&ssl, tlsName.c_str());
    mbedtls_ssl_set_bio(&ssl, &fd, bioSend, bioRecv, nullptr);
    return true;
  }

  bool connectTo(const char* host, int port, bool useTls = false, const char* path = "/"){
    if(!netInit()){ status = "winsock init failed"; return false; }
    close();
    failReason.clear(); reqHead.clear(); respHead.clear(); httpCode = 0; failKind.clear();
    pendHost = host ? host : ""; pendPort = port; pendTls = useTls;
    pendPath = (path && *path) ? path : "/";
    resolving = true; resolveStart = netNow(); nextResolveAt = 0.0; resolveTries = 0;
    status = "resolving " + pendHost;
    netCliLog("connect to %s:%d tls=%d", pendHost.c_str(), pendPort, (int)pendTls);
    return tryResolveAndConnect();
  }

  // one resolve attempt plus the connect. Returns false only when the whole 30 s window is spent.
  bool tryResolveAndConnect(){
    unsigned int ip = 0;
    resolveTries++;
    if(!netResolve(pendHost.c_str(), ip)){
      double el = netNow() - resolveStart;
      if(el >= 30.0){
        resolving = false;
        failKind = "resolve";
        status = "cannot resolve " + pendHost;
        netCliLog("resolve FAILED host=%s tries=%d after=%.1fs, giving up", pendHost.c_str(), resolveTries, el);
        failNow("cannot resolve " + pendHost + " after " + std::to_string((int)el) + "s and " + std::to_string(resolveTries) + " tries");
        return false;
      }
      nextResolveAt = netNow() + 2.0;
      status = "cannot resolve host, retrying";
      netCliLog("resolve host=%s try=%d failed at %.1fs, next try in 2.0s", pendHost.c_str(), resolveTries, el);
      return true;                                  // still trying; poll() comes back to it
    }
    resolving = false;
    netCliLog("resolve host=%s ok try=%d after=%.1fs", pendHost.c_str(), resolveTries, netNow() - resolveStart);
    const char* host = pendHost.c_str();
    int port = pendPort;
    bool useTls = pendTls;
    const char* path = pendPath.c_str();
    fd = socket(NET_AF_INET, NET_SOCK_STREAM, 0);
    if(fd == NET_BAD){ status = "socket failed"; return false; }
    netSetNoDelay(fd);
    netSetNonBlocking(fd);
    NetAddr a;
    netFillAddr(a, ip, port);
    int r = ::connect(fd, NET_CAST_ADDR(&a), (int)sizeof a);
    if(r != 0 && !netWouldBlock()){ status = "connect failed"; failKind = "connect"; netCloseSock(fd); fd = NET_BAD; return false; }
    tls = useTls; tlsReady = false; hsOut.clear(); hsOff = 0;
    tlsName = host;
    if(tls && !tlsStart()){ netCloseSock(fd); fd = NET_BAD; return false; }
    connecting = true;
    status = tls ? "connecting (tls)" : "connecting";
    unsigned char nonce[16];
    for(int i = 0; i < 16; i++) nonce[i] = (unsigned char)(rand() & 255);
    std::string hostHdr = host;
    if(port != (useTls ? 443 : 80)) hostHdr += ":" + std::to_string(port);
    req = std::string("GET ") + (path && *path ? path : "/") + " HTTP/1.1\r\nHost: " + hostHdr +
          "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
          "Sec-WebSocket-Key: " + netBase64(nonce, 16) + "\r\n"
          "User-Agent: MAZEBOUND\r\n\r\n";
    reqHead = req;                       // the selftest prints exactly what went on the wire
    return true;
  }

  // the address join.bat gives: a wss:// URL, a ws:// URL, or host:port
  bool connectToUrl(const char* url){
    NetUrl u;
    if(!netParseUrl(url, u)){ status = "bad address"; return false; }
    return connectTo(u.host.c_str(), u.port, u.tls, u.path.c_str());
  }

  // a failure keeps its reason: close() used to overwrite it with "closed", which is all he ever saw.
  // Every failing path goes through here now.
  void failNow(const std::string& why){
    if(failReason.empty()) failReason = why;
    if(!failKind.empty()) lastKind = failKind;      // survives the next connect attempt clearing failKind
    close();
    // the client retries every 4 s, and each retry clears the heads above. Without this, the second
    // attempt's "connect error" (the edge may answer once and hang up) erases what the first one said.
    if(firstDiag.empty()) firstDiag = describe();
  }

  void close(){
    if(tlsAlloc){
      mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg);
      mbedtls_entropy_free(&ent); mbedtls_x509_crt_free(&ca);
      tlsAlloc = false;
    }
    tls = false; tlsReady = false; hsOut.clear(); hsOff = 0;
    netCloseSock(fd);
    fd = NET_BAD;
    connecting = hs = open = false;
    in.clear(); frag.clear(); outq.clear(); outOff = 0; inbox.clear(); resp.clear();
    status = failReason.empty() ? "closed" : failReason;
  }

  bool send(const void* p, size_t n){
    if(!open) return false;
    netEncode(outq, p, n, 0x2, true);       // client frames are masked
    return true;
  }

  // one read through whichever transport is up; -2 means "nothing right now", -1 means the link is bad
  int readBytes(char* b, int n){
    if(tls && tlsReady){
      int r = mbedtls_ssl_read(&ssl, (unsigned char*)b, (size_t)n);
      if(r > 0) return r;
      if(r == 0) return 0;
      if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return -2;
      return -1;
    }
    int r = (int)recv(fd, b, n, 0);
    if(r >= 0) return r;
    return netWouldBlock() ? -2 : -1;
  }

  // one line for the log: what we sent, what came back, and why the link ended
  std::string describe() const {
    std::string d = "status=" + status;
    if(httpCode) d += " http=" + std::to_string(httpCode);
    auto flatten = [](std::string v){
      std::string o;
      for(char ch : v){
        if(ch == '\r' || ch == '\n'){ if(!o.empty() && o.back() != ' ') o += ' '; }
        else if((unsigned char)ch < 32 || (unsigned char)ch > 126) o += '?';   // no binary in the log
        else o += ch;
      }
      while(!o.empty() && o.back() == ' ') o.pop_back();
      return o;
    };
    if(!reqHead.empty()) d += " | sent: " + flatten(reqHead);
    if(!respHead.empty()) d += " | got: " + flatten(respHead);
    return d;
  }

  void poll(){
    if(resolving && !connecting){
      if(netNow() >= nextResolveAt) tryResolveAndConnect();
      return;
    }
    if(fd == NET_BAD) return;
    unsigned char buf[4096];
    if(connecting){
      bool bad = false;
      if(!netWritable(fd, bad)) return;                 // not done yet, try again next frame
      if(bad){ failed = true; failKind = "connect"; failNow("connect refused"); return; }
      int err = 0;
#ifdef _WIN32
      int el = (int)sizeof err;
#else
      socklen_t el = sizeof err;
#endif
      getsockopt(fd, NET_SOL_SOCKET, NET_SO_ERROR, (char*)&err, &el);
      if(err != 0){ failed = true; failKind = "connect"; failNow("connect error"); return; }
      connecting = false;
      if(tls){ status = "tls handshake"; return; }      // the handshake runs over the next frames
      if(::send(fd, req.data(), (int)req.size(), 0) < 0 && !netWouldBlock()){ failNow("handshake send failed"); return; }
      status = "handshaking";
      return;
    }
    if(tls && !tlsReady){
      int r = mbedtls_ssl_handshake(&ssl);
      if(r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return;
      if(r != 0){ failed = true; failNow("tls failed: " + tlsError(r)); return; }
      tlsReady = true;
      tlsInfo = std::string(mbedtls_ssl_get_version(&ssl)) + " " + mbedtls_ssl_get_ciphersuite(&ssl);
      hsOut = req; hsOff = 0;
      status = "handshaking";
    }
    if(tls && tlsReady && hsOff < hsOut.size()){
      int r = mbedtls_ssl_write(&ssl, (const unsigned char*)hsOut.data() + hsOff, hsOut.size() - hsOff);
      if(r > 0){ txBytes += (unsigned long long)r; hsOff += (size_t)r; }
      else if(r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) return;
      else { failNow("handshake send failed"); return; }
      if(hsOff < hsOut.size()) return;
    }
    for(;;){
      int n = readBytes((char*)buf, (int)sizeof buf);
      if(n > 0){
        rxBytes += (unsigned long long)n;
        if(!hs) resp.append((const char*)buf, (size_t)n);
        else in.insert(in.end(), buf, buf + n);
        if(n < (int)sizeof buf) break;
        continue;
      }
      if(n == 0){ if(!hs) failKind = "noreply"; failNow("peer closed"); return; }
      if(n == -2) break;
      failNow("recv error"); return;
    }
    if(!hs){
      size_t end = resp.find("\r\n\r\n");
      if(end == std::string::npos) return;
      // parse the status line properly. The old test was a substring search for "101" over the whole
      // response, which both missed nothing and told us nothing: a 400 or a 502 came back as "closed".
      int code = 0;
      if(resp.compare(0, 5, "HTTP/") == 0){
        size_t sp = resp.find(' ');
        if(sp != std::string::npos) code = std::atoi(resp.c_str() + sp + 1);
      }
      httpCode = code;
      // keep the head whatever the code: if the edge says 101 and then drops us, that head is the only
      // evidence we get, and "server closed" with no head is what the last build could not explain.
      if(code != 101){
        // Cloudflare's error body ("error code: 502", 16 bytes) often arrives in its own segment after
        // the headers. Wait up to a second for it so the log carries the edge's own words instead of a
        // bare Content-Length.
        for(int round = 0; round < 10; round++){
          int n = readBytes((char*)buf, (int)sizeof buf);
          if(n > 0){ rxBytes += (unsigned long long)n; resp.append((const char*)buf, (size_t)n); continue; }
          if(n == 0 || n == -1) break;                     // closed or broken: nothing more is coming
          netReadable(fd, 100000);                         // wait up to 100 ms per round, 1 s in total
        }
        respHead = resp.substr(0, std::min<size_t>(resp.size(), 900));   // status line, headers, body
        failKind = "refused";
        failNow("handshake refused, the edge said " + std::to_string(code));
        return;
      }
      respHead = resp.substr(0, end + 4);              // headers only: a first WS frame may be glued on
      hs = open = true;
      status = "open";
      return;
    }
    int guard = 0;
    for(;;){
      NetFrame fr;
      int used = netParseFrame(in, fr);
      if(used < 0){ failNow("protocol error"); return; }
      if(used == 0) break;
      in.erase(in.begin(), in.begin() + used);
      if(fr.opcode == 0x8){ if(!hs) failKind = "noreply"; failNow("server closed"); return; }
      if(fr.opcode == 0x9){
        netEncode(outq, fr.payload.data(), fr.payload.size(), 0xA, true);
        continue;
      }
      if(fr.opcode == 0xA) continue;
      if(fr.opcode == 0x0) frag.insert(frag.end(), fr.payload.begin(), fr.payload.end());
      else frag.assign(fr.payload.begin(), fr.payload.end());
      if(fr.fin){ inbox.push_back(std::move(frag)); frag.clear(); }
      if(++guard > 256) break;
    }
    while(!outq.empty()){
      size_t left = outq.size() - outOff;
      int n = 0;
      if(tls && tlsReady){
        int r = mbedtls_ssl_write(&ssl, outq.data() + outOff, left);
        if(r > 0) n = r;
        else if(r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) n = 0;
        else { failNow("send error"); return; }
      } else {
        n = (int)::send(fd, (const char*)outq.data() + outOff, (int)left, 0);
        if(n < 0){
          if(netWouldBlock()) n = 0;
          else { failNow("send error"); return; }
        }
      }
      if(n > 0){
        txBytes += (unsigned long long)n;
        outOff += (size_t)n;
        if(outOff >= outq.size()){ outq.clear(); outOff = 0; }
        continue;
      }
      break;
    }
  }
};
