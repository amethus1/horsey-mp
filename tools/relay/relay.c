// Horsey MP relay: lets players meet without opening ports on their routers.
//
// Every player sends UDP to the relay, so their router lets the answers back in.
// A host asks for a room and gets a four-letter code; players join with the code.
// The relay then passes each packet on to the player it is for, inside the room. It
// does not look inside the packets.
//
// Build and run (Linux or macOS):
//   cc -O2 -o relay relay.c
//   ./relay [PORT] [ADDR]   # default 47900 on every address; open this UDP port in
//                           # the firewall (ADDR 127.0.0.1: this machine only, for tests)
// Windows (build-windows.sh makes relay.exe):
//   x86_64-w64-mingw32-gcc -O2 -o relay.exe relay.c -lws2_32
// Players set HMP_RELAY=your.server:47900 (or relay= in mp.cfg, see the README).
//
// Packet: RelayHdr, then the payload for RL_DATA.
//   RL_REG          host -> relay: give me a room        -> RL_REG_OK code
//   RL_JOIN code    player -> relay: put me in this room -> RL_JOIN_OK tag | RL_ERR
//   RL_DATA tag     to the relay: for member <tag>; from the relay: from member <tag>
//   RL_KEEP         keeps a quiet member in its room (silent for 30 s: out)
//
// Limits, so one address cannot take the relay for itself: at most ROOMS_PER_IP rooms
// hosted and SEATS_PER_IP places in rooms from one IP address (a whole LAN party
// behind one router still fits), and packets of at most MAX_PACKET bytes (the mod
// keeps every packet under about 1200).
#ifdef _WIN32
#define _CRT_RAND_S // rand_s
#endif
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#endif

#define RELAY_MAGIC 0x4c524d48u // "HMRL"
enum { RL_REG = 1, RL_REG_OK, RL_JOIN, RL_JOIN_OK, RL_ERR, RL_DATA, RL_KEEP };
enum { ERR_NO_ROOM = 1, ERR_FULL = 2, ERR_BUSY = 3, ERR_MANY = 5 }; // (4 is the mod's own)

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t op, err;
  uint16_t tag;
  char code[4];
} RelayHdr;

#define ROOMS 512
#define MEMBERS 16 // tag 0 is the host
#define QUIET_MS 30000
#define MAX_PACKET 1400 // header included; bigger ones are dropped
#define ROOMS_PER_IP 4
#define SEATS_PER_IP 24

typedef struct {
  int used;
  struct sockaddr_in addr;
  int64_t last_ms;
} Member;

typedef struct {
  int used;
  char code[4];
  Member m[MEMBERS];
} Room;

static Room g_room[ROOMS];
static sock_t g_sock;
static int64_t g_now;

static int64_t mono_ms(void) {
#ifdef _WIN32
  return (int64_t)GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

static int same(const struct sockaddr_in *a, const struct sockaddr_in *b) {
  return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void reply(const struct sockaddr_in *to, uint8_t op, uint8_t err, uint16_t tag, const char *code) {
  RelayHdr h = {RELAY_MAGIC, op, err, tag, {0}};
  if (code) memcpy(h.code, code, 4);
  sendto(g_sock, (const char *)&h, sizeof h, 0, (const struct sockaddr *)to, sizeof *to);
}

static Room *find_code(const char *code) {
  for (int r = 0; r < ROOMS; r++)
    if (g_room[r].used && !memcmp(g_room[r].code, code, 4)) return &g_room[r];
  return NULL;
}

// The room and tag of the member at this address, or NULL.
static Room *find_member(const struct sockaddr_in *a, int *tag) {
  for (int r = 0; r < ROOMS; r++) {
    if (!g_room[r].used) continue;
    for (int t = 0; t < MEMBERS; t++)
      if (g_room[r].m[t].used && same(&g_room[r].m[t].addr, a)) {
        *tag = t;
        return &g_room[r];
      }
  }
  return NULL;
}

// Rooms hosted by (rooms) and places held by (seats) this IP address.
static void count_ip(uint32_t ip, int *rooms, int *seats) {
  *rooms = *seats = 0;
  for (int r = 0; r < ROOMS; r++) {
    if (!g_room[r].used) continue;
    for (int t = 0; t < MEMBERS; t++)
      if (g_room[r].m[t].used && g_room[r].m[t].addr.sin_addr.s_addr == ip) {
        (*seats)++;
        if (t == 0) (*rooms)++;
      }
  }
}

#ifndef _WIN32
static int g_urandom = -1; // opened once
#endif

static void random_code(char out[4]) {
  static const char k[] = "ABCDEFGHJKLMNPQRSTUVWXYZ"; // no I or O
  uint32_t v = 0;
#ifdef _WIN32
  unsigned int r = 0;
  v = rand_s(&r) == 0 ? (uint32_t)r : (uint32_t)rand() ^ (uint32_t)g_now;
#else
  if (g_urandom < 0) g_urandom = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (g_urandom < 0 || read(g_urandom, &v, sizeof v) != (ssize_t)sizeof v) v = (uint32_t)rand() ^ (uint32_t)g_now;
#endif
  for (int i = 0; i < 4; i++) {
    out[i] = k[v % 24];
    v /= 24;
  }
}

static void expire(void) {
  for (int r = 0; r < ROOMS; r++) {
    Room *rm = &g_room[r];
    if (!rm->used) continue;
    for (int t = 0; t < MEMBERS; t++)
      if (rm->m[t].used && g_now - rm->m[t].last_ms > QUIET_MS) rm->m[t].used = 0;
    if (!rm->m[0].used) { // no host, no room
      printf("room %.4s closed\n", rm->code);
      memset(rm, 0, sizeof *rm);
    }
  }
}

static void on_packet(const struct sockaddr_in *from, uint8_t *buf, int n) {
  RelayHdr h;
  if (n < (int)sizeof h || n > MAX_PACKET) return;
  memcpy(&h, buf, sizeof h);
  if (h.magic != RELAY_MAGIC) return;
  int tag = -1;
  Room *rm = find_member(from, &tag);
  if (rm) rm->m[tag].last_ms = g_now;
  switch (h.op) {
  case RL_REG:
    if (rm && tag == 0) { // asked again (the answer was lost)
      reply(from, RL_REG_OK, 0, 0, rm->code);
      return;
    }
    if (rm) rm->m[tag].used = 0; // leaves the room it was in
    int rooms, seats;
    count_ip(from->sin_addr.s_addr, &rooms, &seats);
    if (rooms >= ROOMS_PER_IP || seats >= SEATS_PER_IP) {
      reply(from, RL_ERR, ERR_MANY, 0, NULL);
      return;
    }
    for (int r = 0; r < ROOMS; r++) {
      if (g_room[r].used) continue;
      Room *nr = &g_room[r];
      do random_code(nr->code);
      while (find_code(nr->code));
      nr->used = 1;
      nr->m[0] = (Member){1, *from, g_now};
      printf("room %.4s opened\n", nr->code);
      reply(from, RL_REG_OK, 0, 0, nr->code);
      return;
    }
    reply(from, RL_ERR, ERR_BUSY, 0, NULL);
    return;
  case RL_JOIN: {
    Room *want = find_code(h.code);
    if (rm && rm == want) {
      reply(from, RL_JOIN_OK, 0, (uint16_t)tag, want->code);
      return;
    }
    if (!want) {
      reply(from, RL_ERR, ERR_NO_ROOM, 0, NULL);
      return;
    }
    if (rm) rm->m[tag].used = 0;
    int rooms, seats;
    count_ip(from->sin_addr.s_addr, &rooms, &seats);
    if (seats >= SEATS_PER_IP) {
      reply(from, RL_ERR, ERR_MANY, 0, NULL);
      return;
    }
    for (int t = 1; t < MEMBERS; t++) {
      if (want->m[t].used) continue;
      want->m[t] = (Member){1, *from, g_now};
      printf("room %.4s: member %d joined\n", want->code, t);
      reply(from, RL_JOIN_OK, 0, (uint16_t)t, want->code);
      return;
    }
    reply(from, RL_ERR, ERR_FULL, 0, NULL);
    return;
  }
  case RL_DATA: {
    if (!rm || h.tag >= MEMBERS || !rm->m[h.tag].used || h.tag == tag) return;
    RelayHdr out = {RELAY_MAGIC, RL_DATA, 0, (uint16_t)tag, {0}};
    memcpy(buf, &out, sizeof out);
    sendto(g_sock, (const char *)buf, n, 0, (const struct sockaddr *)&rm->m[h.tag].addr, sizeof rm->m[h.tag].addr);
    return;
  }
  default: // RL_KEEP: the time stamp above is all it does
    return;
  }
}

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 47900;
#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    fprintf(stderr, "WSAStartup failed\n");
    return 1;
  }
#endif
  g_sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (g_sock == BAD_SOCK) {
    perror("socket");
    return 1;
  }
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (argc > 2 && inet_pton(AF_INET, argv[2], &a.sin_addr) != 1) {
    fprintf(stderr, "bad address %s\n", argv[2]);
    return 1;
  }
  a.sin_port = htons((uint16_t)port);
  if (bind(g_sock, (struct sockaddr *)&a, sizeof a) != 0) {
    perror("bind");
    return 1;
  }
#ifdef _WIN32
  DWORD tv = 1000; // wake once a second to close quiet rooms
  setsockopt(g_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
  // a member who left shows up as an error on the next receive: not one here
  BOOL off = FALSE;
  DWORD got = 0;
  WSAIoctl(g_sock, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &got, NULL, NULL);
  setvbuf(stdout, NULL, _IONBF, 0); // Windows has no line buffering
#else
  struct timeval tv = {1, 0}; // wake once a second to close quiet rooms
  setsockopt(g_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setvbuf(stdout, NULL, _IOLBF, 0);
#endif
  printf("Horsey MP relay on UDP port %d\n", port);
  static uint8_t buf[MAX_PACKET + 1]; // one more: a packet that fills it is too big
  int64_t last_expire = 0;
  for (;;) {
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    int n = (int)recvfrom(g_sock, (char *)buf, (int)sizeof buf, 0, (struct sockaddr *)&from, &fl);
    g_now = mono_ms();
    if (n > 0) on_packet(&from, buf, (int)n);
    if (g_now - last_expire > 1000) {
      expire();
      last_expire = g_now;
    }
  }
}
