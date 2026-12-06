// Peer-to-peer UDP for Horsey MP: one non-blocking socket, polled once per frame
// from the game's main thread (no threads). Peers are added by address
// ("connect HOST:PORT") or learned when a valid packet arrives from them, so only
// one player needs to know the other's address.
#include "net.h"

#include "hmp.h"
#include "plat.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#define sock_err() WSAGetLastError()
#define ERR_WOULDBLOCK WSAEWOULDBLOCK
#define ERR_NOBUFS WSAENOBUFS
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

static const char *sock_strerror(int e) {
  static char buf[256];
  if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)e,
                      0, buf, sizeof buf, NULL))
    snprintf(buf, sizeof buf, "error %d", e);
  size_t n = strlen(buf); // FormatMessage ends with a line break
  while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == '.')) buf[--n] = 0;
  return buf;
}

static bool sock_init(void) {
  static bool done;
  if (done) return true;
  WSADATA w;
  if (WSAStartup(MAKEWORD(2, 2), &w) != 0) {
    hmp_log("net: WSAStartup failed");
    return false;
  }
  done = true;
  return true;
}

static void set_nonblocking(sock_t s) {
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
  // Windows reports an ICMP "port unreachable" (a player who left) as an error on the
  // next recvfrom, which would end that frame's reading early: turn that off.
  BOOL off = FALSE;
  DWORD got = 0;
  WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &got, NULL, NULL);
}
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#define sock_err() errno
#define sock_strerror strerror
#define ERR_WOULDBLOCK EAGAIN
#define ERR_NOBUFS ENOBUFS

static bool sock_init(void) { return true; }

static void set_nonblocking(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); }
#endif

static sock_t g_sock = BAD_SOCK;
static int g_port;

bool net_open(const char *bind_host, int port) {
  if (!sock_init()) return false;
  if (g_sock != BAD_SOCK) close_sock(g_sock); // opened again: the old socket goes
  g_sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (g_sock == BAD_SOCK) {
    hmp_log("net: socket failed: %s", sock_strerror(sock_err()));
    return false;
  }
  set_nonblocking(g_sock);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  if (inet_pton(AF_INET, bind_host, &a.sin_addr) != 1) a.sin_addr.s_addr = htonl(INADDR_ANY);
  // If the port is taken (another copy on this Mac), try the next few. Port 0: any
  // free port, which the system picks.
  for (int p = port; p < (port ? port + 10 : 1); p++) {
    a.sin_port = htons((uint16_t)p);
    if (bind(g_sock, (struct sockaddr *)&a, sizeof a) == 0) {
      struct sockaddr_in got;
      socklen_t gl = sizeof got;
      g_port = getsockname(g_sock, (struct sockaddr *)&got, &gl) == 0 ? ntohs(got.sin_port) : p;
      p = g_port;
      hmp_log("net: listening on %s:%d (UDP)", bind_host, p);
      return true;
    }
  }
  hmp_log("net: could not bind %s:%d-%d: %s", bind_host, port, port + 9,
          sock_strerror(sock_err()));
  close_sock(g_sock);
  g_sock = BAD_SOCK;
  return false;
}

int net_port(void) { return g_port; }

bool net_resolve(const char *host_port, NetAddr *out) {
  char host[256];
  snprintf(host, sizeof host, "%s", host_port);
  char *colon = strrchr(host, ':');
  int port = 47800;
  if (colon) {
    *colon = 0;
    port = atoi(colon + 1);
  }
  if (port <= 0 || port > 65535 || !sock_init()) return false;
  struct addrinfo hints, *res = NULL;
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return false;
  memset(out, 0, sizeof *out);
  out->ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
  out->port = htons((uint16_t)port);
  freeaddrinfo(res);
  return true;
}

void net_addr_str(const NetAddr *a, char *out, size_t n) {
  char ip[INET_ADDRSTRLEN] = "?";
  struct in_addr in;
  memcpy(&in, &a->ip, sizeof in);
  inet_ntop(AF_INET, &in, ip, sizeof ip);
  snprintf(out, n, "%s:%u", ip, ntohs(a->port));
}

static void relay_send(const NetAddr *to, const void *data, size_t len);
static int relay_recv(uint8_t *buf, int n, NetAddr *from);
static bool g_relay;
static NetAddr g_relay_addr;

void net_send(const NetAddr *to, const void *data, size_t len) {
  if (g_sock == BAD_SOCK) return;
  if (g_relay) {
    relay_send(to, data, len);
    return;
  }
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = to->ip;
  a.sin_port = to->port;
  if (sendto(g_sock, data, (int)len, 0, (struct sockaddr *)&a, sizeof a) < 0) {
    int e = sock_err();
    static int s_errs; // say so, a few times (a packet too big, no route, ...)
    if (e != ERR_WOULDBLOCK && e != ERR_NOBUFS && s_errs++ < 5)
      hmp_log("net: send of %zu bytes failed: %s", len, sock_strerror(e));
  }
}

int net_recv(void *buf, size_t cap, NetAddr *from) {
  if (g_sock == BAD_SOCK) return -1;
  struct sockaddr_in a;
  for (;;) {
    socklen_t al = sizeof a;
    int n = (int)recvfrom(g_sock, buf, (int)cap, 0, (struct sockaddr *)&a, &al);
    if (n < 0) return -1;
    if (!g_relay) {
      from->ip = a.sin_addr.s_addr;
      from->port = a.sin_port;
      return (int)n;
    }
    if (a.sin_addr.s_addr != g_relay_addr.ip || a.sin_port != g_relay_addr.port) continue;
    int m = relay_recv(buf, (int)n, from);
    if (m >= 0) return m;
  }
}

// ---------------------------------------------------------------- relay
//
// Through a relay server (tools/relay/relay.c) that every player connects out to,
// so nobody has to open a port on their router. The host registers and gets a room
// code; players join with the code. Peers then have stand-in addresses: ip 0 and
// port = their tag in the room (the host is tag 0). net_send and net_recv wrap and
// unwrap the relay's header, so the rest of the mod does not know the difference.

#define RELAY_MAGIC 0x4c524d48u // "HMRL"
enum { RL_REG = 1, RL_REG_OK, RL_JOIN, RL_JOIN_OK, RL_ERR, RL_DATA, RL_KEEP };

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t op, err;
  uint16_t tag;   // RL_DATA: to (sent) or from (received); RL_JOIN_OK: mine
  char code[4];   // RL_REG_OK, RL_JOIN
} RelayHdr;

static int g_relay_state; // NET_RELAY_*
static char g_room[5];
static int g_relay_err;
static int64_t g_relay_sent_ms, g_relay_start_ms;

static int64_t mono_ms(void) { return (int64_t)(plat_mono_ns() / 1000000u); }

static void relay_raw(const RelayHdr *h, const void *body, size_t len) {
  uint8_t buf[sizeof *h + 16384];
  if (len > 16384) return;
  memcpy(buf, h, sizeof *h);
  if (len) memcpy(buf + sizeof *h, body, len);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = g_relay_addr.ip;
  a.sin_port = g_relay_addr.port;
  sendto(g_sock, (const char *)buf, (int)(sizeof *h + len), 0, (struct sockaddr *)&a, sizeof a);
  g_relay_sent_ms = mono_ms();
}

static void relay_hello(void) {
  RelayHdr h = {RELAY_MAGIC, g_room[0] ? RL_JOIN : RL_REG, 0, 0, {0}};
  if (g_room[0]) memcpy(h.code, g_room, 4);
  relay_raw(&h, NULL, 0);
}

bool net_relay_open(const char *relay, const char *code) {
  if (!net_resolve(relay, &g_relay_addr)) {
    hmp_log("net: cannot resolve the relay %s", relay);
    return false;
  }
  if (g_sock == BAD_SOCK && !net_open("0.0.0.0", 0)) return false;
  g_relay = true;
  memset(g_room, 0, sizeof g_room);
  if (code) {
    for (int i = 0; i < 4 && code[i]; i++) g_room[i] = (char)toupper((unsigned char)code[i]);
  }
  g_relay_state = NET_RELAY_WAITING;
  g_relay_err = 0;
  g_relay_start_ms = mono_ms();
  relay_hello();
  hmp_log("net: relay %s, %s", relay, code ? "joining a room" : "asking for a room");
  return true;
}

int net_relay_state(void) { return g_relay ? g_relay_state : NET_RELAY_OFF; }
const char *net_relay_code(void) { return g_room; }
int net_relay_error(void) { return g_relay_err; }

// Once a frame: say hello again until the relay answers, then keep the room alive.
void net_tick(void) {
  if (!g_relay) return;
  int64_t now = mono_ms();
  if (g_relay_state == NET_RELAY_WAITING) {
    if (now - g_relay_start_ms > 10000) {
      g_relay_state = NET_RELAY_FAILED;
      g_relay_err = 0; // no answer
      hmp_log("net: the relay does not answer");
    } else if (now - g_relay_sent_ms > 700) {
      relay_hello();
    }
  } else if (g_relay_state == NET_RELAY_READY && now - g_relay_sent_ms > 5000) {
    RelayHdr h = {RELAY_MAGIC, RL_KEEP, 0, 0, {0}};
    relay_raw(&h, NULL, 0);
  }
}

static void relay_send(const NetAddr *to, const void *data, size_t len) {
  if (g_relay_state != NET_RELAY_READY) return;
  RelayHdr h = {RELAY_MAGIC, RL_DATA, 0, ntohs(to->port), {0}};
  relay_raw(&h, data, len);
}

// A packet from the relay: its own answers are handled here (returns -1), data is
// unwrapped into buf with the sender's stand-in address.
static int relay_recv(uint8_t *buf, int n, NetAddr *from) {
  RelayHdr h;
  if (n < (int)sizeof h) return -1;
  memcpy(&h, buf, sizeof h);
  if (h.magic != RELAY_MAGIC) return -1;
  switch (h.op) {
  case RL_REG_OK:
    if (g_relay_state == NET_RELAY_WAITING) {
      memcpy(g_room, h.code, 4);
      g_room[4] = 0;
      g_relay_state = NET_RELAY_READY;
      hmp_log("net: relay room %s", g_room);
    }
    return -1;
  case RL_JOIN_OK:
    if (g_relay_state == NET_RELAY_WAITING) {
      g_relay_state = NET_RELAY_READY;
      hmp_log("net: in relay room %s as %u", g_room, h.tag);
    }
    return -1;
  case RL_ERR:
    if (g_relay_state == NET_RELAY_WAITING) {
      g_relay_state = NET_RELAY_FAILED;
      g_relay_err = h.err;
      hmp_log("net: the relay says no (%d)", h.err);
    }
    return -1;
  case RL_DATA:
    memmove(buf, buf + sizeof h, (size_t)n - sizeof h);
    from->ip = 0;
    from->port = htons(h.tag);
    return n - (int)sizeof h;
  default:
    return -1;
  }
}

void net_lan_ip(char *out, size_t n) {
#ifdef _WIN32
  // The address of the interface with the default route: "connect" a UDP socket
  // (nothing is sent) and ask which address it got.
  out[0] = 0;
  if (!sock_init()) return;
  sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s == BAD_SOCK) return;
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(53);
  inet_pton(AF_INET, "192.0.2.1", &a.sin_addr); // a documentation address: never used
  socklen_t al = sizeof a;
  if (connect(s, (struct sockaddr *)&a, sizeof a) == 0 &&
      getsockname(s, (struct sockaddr *)&a, &al) == 0 && a.sin_addr.s_addr != 0)
    inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)n);
  close_sock(s);
#else
  struct ifaddrs *ifs = NULL;
  out[0] = 0;
  if (getifaddrs(&ifs) != 0) return;
  for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
    if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) ||
        !(i->ifa_flags & IFF_UP))
      continue;
    inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, out, (socklen_t)n);
    if (!strncmp(i->ifa_name, "en", 2)) break; // Wi-Fi or Ethernet first
  }
  freeifaddrs(ifs);
#endif
}

void net_close(void) {
  if (g_sock != BAD_SOCK) close_sock(g_sock);
  g_sock = BAD_SOCK;
  g_port = 0;
  g_relay = false;
  g_relay_state = NET_RELAY_OFF;
  g_room[0] = 0;
}
