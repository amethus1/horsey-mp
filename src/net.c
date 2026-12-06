// Peer-to-peer UDP for Horsey MP: one non-blocking socket, polled once per frame
// from the game's main thread. Only looking up a name (the relay's, or a host's
// given by name) runs on a thread of its own, so a slow DNS never stalls the game. Peers are added by address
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
#include <pthread.h>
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
#include <stdatomic.h>

// A detached thread running fn(arg); 0 when it started, else an error number.
#ifdef _WIN32
typedef struct {
  void *(*fn)(void *);
  void *arg;
} ThreadStart;
static DWORD WINAPI thread_tramp(LPVOID p) {
  ThreadStart s = *(ThreadStart *)p;
  free(p);
  s.fn(s.arg);
  return 0;
}
static int start_detached(void *(*fn)(void *), void *arg) {
  ThreadStart *s = malloc(sizeof *s);
  if (!s) return ENOMEM;
  s->fn = fn;
  s->arg = arg;
  HANDLE h = CreateThread(NULL, 0, thread_tramp, s, 0, NULL);
  if (!h) {
    free(s);
    return (int)GetLastError();
  }
  CloseHandle(h);
  return 0;
}
// 0..n-1, for the test packet loss only.
static unsigned rand_below(unsigned n) {
  static bool seeded;
  if (!seeded) {
    srand((unsigned)GetTickCount());
    seeded = true;
  }
  return (unsigned)rand() % n;
}
#else
static int start_detached(void *(*fn)(void *), void *arg) {
  pthread_t t;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  int err = pthread_create(&t, &at, fn, arg);
  pthread_attr_destroy(&at);
  return err;
}
static unsigned rand_below(unsigned n) { return arc4random_uniform(n); }
#endif

static sock_t g_sock = BAD_SOCK;
static int g_port;
static bool g_beacon_set; // the session socket is set up for net_beacon

bool net_open(const char *bind_host, int port) {
  if (!sock_init()) return false;
  if (g_sock != BAD_SOCK) close_sock(g_sock); // opened again: the old socket goes
  g_beacon_set = false;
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

// "host:port" (port 47800 when left out) into its parts; false when the port is bad.
static bool split_host_port(const char *host_port, char *host, size_t hn, int *port) {
  snprintf(host, hn, "%s", host_port);
  char *colon = strrchr(host, ':');
  *port = 47800;
  if (colon) {
    *colon = 0;
    *port = atoi(colon + 1);
  }
  return *port > 0 && *port <= 65535 && host[0];
}

// A name lookup, which can take seconds (it blocks), so it runs on its own thread.
// The game's thread polls it; if the game stops waiting first (net_close), whichever
// side is last frees it.
enum { LOOK_RUNNING = 0, LOOK_OK, LOOK_FAILED, LOOK_ABANDONED };
typedef struct {
  char host[256];
  int port;
  NetAddr addr;
  _Atomic int state;
} Lookup;
static Lookup *g_look; // the lookup under way, NULL none

static bool lookup_now(const char *host, int port, NetAddr *out) {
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

static void *lookup_run(void *arg) {
  Lookup *l = arg;
  NetAddr a;
  bool ok = lookup_now(l->host, l->port, &a);
  l->addr = a;
  int running = LOOK_RUNNING;
  if (!atomic_compare_exchange_strong(&l->state, &running, ok ? LOOK_OK : LOOK_FAILED))
    free(l); // nobody is waiting for it any more
  return NULL;
}

static void lookup_drop(void) {
  if (!g_look) return;
  int running = LOOK_RUNNING;
  if (!atomic_compare_exchange_strong(&g_look->state, &running, LOOK_ABANDONED))
    free(g_look); // it had finished: nobody else holds it
  g_look = NULL;
}

bool net_lookup_start(const char *host_port) {
  lookup_drop();
  if (!sock_init()) return false; // Windows: lookups need Winsock started
  Lookup *l = calloc(1, sizeof *l);
  if (!l) return false;
  if (!split_host_port(host_port, l->host, sizeof l->host, &l->port)) {
    free(l);
    return false;
  }
  struct in_addr in;
  if (inet_pton(AF_INET, l->host, &in) == 1) { // a number: nothing to look up
    l->addr.ip = in.s_addr;
    l->addr.port = htons((uint16_t)l->port);
    atomic_store(&l->state, LOOK_OK);
    g_look = l;
    return true;
  }
  atomic_store(&l->state, LOOK_RUNNING);
  int err = start_detached(lookup_run, l);
  if (err) {
    hmp_log("net: cannot start a lookup thread (%d)", err);
    free(l);
    return false;
  }
  g_look = l;
  return true;
}

int net_lookup_poll(NetAddr *out) {
  if (!g_look) return NET_LOOKUP_FAILED;
  int st = atomic_load(&g_look->state);
  if (st == LOOK_RUNNING) return NET_LOOKUP_WAITING;
  if (st == LOOK_OK) *out = g_look->addr;
  free(g_look);
  g_look = NULL;
  return st == LOOK_OK ? NET_LOOKUP_OK : NET_LOOKUP_FAILED;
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

// Tests: HMP_LOSS=N drops N% of the packets this copy sends, as a bad network would.
static bool lose_one(void) {
  static int loss = -1;
  if (loss < 0) {
    const char *e = getenv("HMP_LOSS");
    loss = e ? atoi(e) : 0;
    if (loss) hmp_log("net: dropping %d%% of packets sent (HMP_LOSS)", loss);
  }
  return loss > 0 && (int)rand_below(100) < loss;
}

void net_send(const NetAddr *to, const void *data, size_t len) {
  if (g_sock == BAD_SOCK || lose_one()) return;
  if (g_relay) {
    relay_send(to, data, len);
    return;
  }
  if (!to->port) return; // an address still being looked up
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
static bool g_relay_looking; // the relay's name is being looked up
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
  if (!net_lookup_start(relay)) {
    hmp_log("net: bad relay address %s", relay);
    return false;
  }
  memset(&g_relay_addr, 0, sizeof g_relay_addr);
  g_relay_looking = true;
  if (g_sock == BAD_SOCK && !net_open("0.0.0.0", 0)) return false;
  g_relay = true;
  memset(g_room, 0, sizeof g_room);
  if (code) {
    for (int i = 0; i < 4 && code[i]; i++) g_room[i] = (char)toupper((unsigned char)code[i]);
  }
  g_relay_state = NET_RELAY_WAITING;
  g_relay_err = 0;
  g_relay_start_ms = mono_ms();
  net_tick(); // a numeric address says hello at once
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
  if (g_relay_looking) {
    int r = net_lookup_poll(&g_relay_addr);
    if (r == NET_LOOKUP_FAILED) {
      g_relay_looking = false;
      g_relay_state = NET_RELAY_FAILED;
      g_relay_err = NET_RELAY_NO_NAME;
      hmp_log("net: cannot find the relay");
      return;
    }
    if (r == NET_LOOKUP_WAITING && now - g_relay_start_ms <= 10000) return;
    g_relay_looking = false;
    if (r == NET_LOOKUP_OK) {
      relay_hello();
      return;
    }
  }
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
  lookup_drop();
  g_relay_looking = false;
  if (g_sock != BAD_SOCK) close_sock(g_sock);
  g_sock = BAD_SOCK;
  g_port = 0;
  g_relay = false;
  g_relay_state = NET_RELAY_OFF;
  g_room[0] = 0;
}

// ---------------------------------------------------------------- games nearby
//
// A host says it is there once a second to the local network: a small packet to a
// multicast group, one hop, from its session socket (so a player nearby can join it at
// the address it came from). Copies not in a session listen on the group. The host's
// own Mac hears it too, so copies side by side find each other; with HMP_BIND (tests)
// it goes over the loopback only.

static struct in_addr find_iface(const char *bind_host) {
  struct in_addr a;
  if (!bind_host || inet_pton(AF_INET, bind_host, &a) != 1) a.s_addr = htonl(INADDR_ANY);
  return a; // INADDR_ANY: the system's choice (the network with the default route)
}

void net_beacon(const char *bind_host, const void *data, size_t len) {
  if (g_sock == BAD_SOCK) return;
  if (!g_beacon_set) {
    g_beacon_set = true;
#ifdef _WIN32
    DWORD ttl = 1;
#else
    unsigned char ttl = 1;
#endif
    setsockopt(g_sock, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof ttl);
    struct in_addr ifa = find_iface(bind_host);
    if (ifa.s_addr != htonl(INADDR_ANY))
      setsockopt(g_sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&ifa, sizeof ifa);
  }
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(NET_FIND_PORT);
  inet_pton(AF_INET, NET_FIND_GROUP, &a.sin_addr);
  if (sendto(g_sock, data, (int)len, 0, (struct sockaddr *)&a, sizeof a) < 0) {
    static int s_errs;
    if (s_errs++ < 3) hmp_log("net: game-nearby note not sent: %s", sock_strerror(sock_err()));
  }
}

static sock_t g_find = BAD_SOCK;

bool net_find_listen(const char *bind_host) {
  if (g_find != BAD_SOCK) return true;
  if (!sock_init()) return false;
  sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s == BAD_SOCK) return false;
  int on = 1; // every copy on this computer listens on the same port
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof on);
#ifdef SO_REUSEPORT
  setsockopt(s, SOL_SOCKET, SO_REUSEPORT, (const char *)&on, sizeof on);
#endif
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(NET_FIND_PORT);
#ifdef _WIN32
  a.sin_addr.s_addr = htonl(INADDR_ANY); // Windows cannot bind to the group
#else
  inet_pton(AF_INET, NET_FIND_GROUP, &a.sin_addr); // the group's packets only
#endif
  struct ip_mreq m;
  memset(&m, 0, sizeof m);
  inet_pton(AF_INET, NET_FIND_GROUP, &m.imr_multiaddr);
  m.imr_interface = find_iface(bind_host);
  if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 ||
      setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&m, sizeof m) != 0) {
    static int s_errs;
    if (s_errs++ < 3) hmp_log("net: cannot listen for games nearby: %s", sock_strerror(sock_err()));
    close_sock(s);
    return false;
  }
  set_nonblocking(s);
  g_find = s;
  hmp_log("net: listening for games nearby");
  return true;
}

int net_find_recv(void *buf, size_t cap, NetAddr *from) {
  if (g_find == BAD_SOCK) return -1;
  struct sockaddr_in a;
  socklen_t al = sizeof a;
  int n = (int)recvfrom(g_find, buf, (int)cap, 0, (struct sockaddr *)&a, &al);
  if (n < 0) return -1;
  from->ip = a.sin_addr.s_addr;
  from->port = a.sin_port;
  return n;
}

void net_find_close(void) {
  if (g_find != BAD_SOCK) close_sock(g_find);
  g_find = BAD_SOCK;
}
