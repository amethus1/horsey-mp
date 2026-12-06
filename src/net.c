// Peer-to-peer UDP for Horsey MP: one non-blocking socket, polled once per frame
// from the game's main thread (no threads). Peers are added by address
// ("connect HOST:PORT") or learned when a valid packet arrives from them, so only
// one player needs to know the other's address.
#include "net.h"

#include "hmp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_sock = -1;
static int g_port;

bool net_open(const char *bind_host, int port) {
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
  // If the port is taken (another copy on this Mac), try the next few.
  for (int p = port; p < port + 10; p++) {
    a.sin_port = htons((uint16_t)p);
    if (bind(g_sock, (struct sockaddr *)&a, sizeof a) == 0) {
      g_port = p;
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

void net_send(const NetAddr *to, const void *data, size_t len) {
  if (g_sock < 0) return;
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = to->ip;
  a.sin_port = to->port;
  sendto(g_sock, data, len, 0, (struct sockaddr *)&a, sizeof a);
}

int net_recv(void *buf, size_t cap, NetAddr *from) {
  if (g_sock < 0) return -1;
  struct sockaddr_in a;
  socklen_t al = sizeof a;
  ssize_t n = recvfrom(g_sock, buf, cap, 0, (struct sockaddr *)&a, &al);
  if (n < 0) return -1;
  from->ip = a.sin_addr.s_addr;
  from->port = a.sin_port;
  return (int)n;
}
