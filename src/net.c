// Peer-to-peer UDP for Horsey MP: one non-blocking socket, polled once per frame
// from the game's main thread (no threads). Peers are added by address
// ("connect HOST:PORT") or learned when a valid packet arrives from them, so only
// one player needs to know the other's address.
#include "net.h"

#include "hmp.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_sock = -1;
static int g_port;

bool net_open(const char *bind_host, int port) {
  if (g_sock >= 0) close(g_sock); // opened again: the old socket goes
  g_sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (g_sock < 0) {
    hmp_log("net: socket failed: %s", strerror(errno));
    return false;
  }
  fcntl(g_sock, F_SETFL, fcntl(g_sock, F_GETFL) | O_NONBLOCK);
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
  hmp_log("net: could not bind %s:%d-%d: %s", bind_host, port, port + 9, strerror(errno));
  close(g_sock);
  g_sock = -1;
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
  if (port <= 0 || port > 65535) return false;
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
  struct in_addr in = {a->ip};
  inet_ntop(AF_INET, &in, ip, sizeof ip);
  snprintf(out, n, "%s:%u", ip, ntohs(a->port));
}

static void relay_send(const NetAddr *to, const void *data, size_t len);
static int relay_recv(uint8_t *buf, int n, NetAddr *from);
static bool g_relay;
static NetAddr g_relay_addr;

void net_send(const NetAddr *to, const void *data, size_t len) {
  if (g_sock < 0) return;
  if (g_relay) {
    relay_send(to, data, len);
    return;
  }
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = to->ip;
  a.sin_port = to->port;
  if (sendto(g_sock, data, len, 0, (struct sockaddr *)&a, sizeof a) < 0 && errno != EAGAIN && errno != ENOBUFS) {
    static int s_errs; // say so, a few times (a packet too big, no route, ...)
    if (s_errs++ < 5) hmp_log("net: send of %zu bytes failed: %s", len, strerror(errno));
  }
}

int net_recv(void *buf, size_t cap, NetAddr *from) {
  if (g_sock < 0) return -1;
  struct sockaddr_in a;
  socklen_t al = sizeof a;
  for (;;) {
    ssize_t n = recvfrom(g_sock, buf, cap, 0, (struct sockaddr *)&a, &al);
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

static int64_t mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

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
  sendto(g_sock, buf, sizeof *h + len, 0, (struct sockaddr *)&a, sizeof a);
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
  if (g_sock < 0 && !net_open("0.0.0.0", 0)) return false;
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
}

void net_close(void) {
  if (g_sock >= 0) close(g_sock);
  g_sock = -1;
  g_port = 0;
  g_relay = false;
  g_relay_state = NET_RELAY_OFF;
  g_room[0] = 0;
}
