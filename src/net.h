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
// Looking up "host:port" (a name or a number), off the game's thread: start it, then
// poll once a frame until it is not NET_LOOKUP_WAITING. One lookup at a time.
enum { NET_LOOKUP_WAITING = 0, NET_LOOKUP_OK, NET_LOOKUP_FAILED };
bool net_lookup_start(const char *host_port); // false: not an address
int net_lookup_poll(NetAddr *out);
void net_addr_str(const NetAddr *a, char *out, size_t n);
void net_send(const NetAddr *to, const void *data, size_t len);
int net_recv(void *buf, size_t cap, NetAddr *from); // -1 when nothing is waiting

// Relay (see net.c): code NULL asks for a new room (the host), else joins that room.
// Peers are then reached at ip 0, port = their tag (the host: tag 0).
enum { NET_RELAY_OFF = 0, NET_RELAY_WAITING, NET_RELAY_READY, NET_RELAY_FAILED };
enum { NET_RELAY_NO_ROOM = 1, NET_RELAY_FULL = 2, NET_RELAY_BUSY = 3, NET_RELAY_NO_NAME = 4, NET_RELAY_MANY = 5 }; // net_relay_error
bool net_relay_open(const char *relay, const char *code);
int net_relay_state(void);
const char *net_relay_code(void); // the room's code ("" until the relay answers)
int net_relay_error(void);
void net_tick(void); // once a frame
// This Mac's address on the local network ("" none), for players nearby.
void net_lan_ip(char *out, size_t n);
void net_close(void); // leave: the socket and any relay room

// Games nearby (see net.c): a host's note to the local network, sent from the session
// socket (also when it plays through a relay), and listening for them.
#define NET_FIND_GROUP "239.255.72.77"
#define NET_FIND_PORT 47799
void net_beacon(const char *bind_host, const void *data, size_t len);
bool net_find_listen(const char *bind_host); // true when listening (opens it once)
int net_find_recv(void *buf, size_t cap, NetAddr *from); // -1 when nothing is waiting
void net_find_close(void);
