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

// Relay (see net.c): code NULL asks for a new room (the host), else joins that room.
// Peers are then reached at ip 0, port = their tag (the host: tag 0).
enum { NET_RELAY_OFF = 0, NET_RELAY_WAITING, NET_RELAY_READY, NET_RELAY_FAILED };
enum { NET_RELAY_NO_ROOM = 1, NET_RELAY_FULL = 2, NET_RELAY_BUSY = 3 }; // net_relay_error
bool net_relay_open(const char *relay, const char *code);
int net_relay_state(void);
const char *net_relay_code(void); // the room's code ("" until the relay answers)
int net_relay_error(void);
void net_tick(void); // once a frame
// This Mac's address on the local network ("" none), for players nearby.
void net_lan_ip(char *out, size_t n);
void net_close(void); // leave: the socket and any relay room
