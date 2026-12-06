// Peer-to-peer UDP (src/net.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint32_t ip;   // network byte order
  uint16_t port; // network byte order
} NetAddr;

bool net_open(const char *bind_host, int port);
int net_port(void);
bool net_resolve(const char *host_port, NetAddr *out);
void net_addr_str(const NetAddr *a, char *out, size_t n);
void net_send(const NetAddr *to, const void *data, size_t len);
int net_recv(void *buf, size_t cap, NetAddr *from); // -1 when nothing is waiting
