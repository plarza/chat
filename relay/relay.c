// What a call needs of a server when two people can't reach each other: STUN (RFC 8489) tells each how it looks from outside, and TURN (RFC 8656)
// carries their packets. They're sealed between the two: nothing in here can open them.
//
// One UDP port does for all of it. An address that TURN gives out isn't on any network, only a name for the place in here: so it carries packets
// between people who both came to it, never out to anybody else, and needs no secret. Browsers insist on a password: it's "chat", which everybody has. RELAY_LISTEN: an address and a port.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

enum {
  PLACES = 1024,                                              // all of them
  EACH = 16,                                                  // from one address
  PEERS = 16,                                                 // whom one may hear
  LASTS = 600,                                                // seconds, unless it's asked for again
  RATE = 1 << 21,                                             // bytes a second from one: a film in 1080p and its sound
  PACKET = 1600, AT_ONCE = 32,
};
enum { BINDING = 1, ALLOCATE = 3, REFRESH = 4, SEND = 6, DATA = 7, PERMIT = 8, CHANNEL = 9 };
enum { A_MAPPED = 0x20, A_NUMBER = 0x0c, A_LIFETIME = 0x0d, A_PEER = 0x12, A_DATA = 0x13, A_RELAYED = 0x16, A_TRANSPORT = 0x19, A_ERROR = 0x09, A_PROOF = 0x08, A_REALM = 0x14, A_NONCE = 0x15 };
#define COOKIE 0x2112a442u

typedef struct { uint16_t place, channel; uint32_t secret; } Peer;   // channel 0: none
typedef struct {
  uint32_t ip;
  uint16_t port;                                              // both as they came, 0: nobody's
  uint16_t name;                                              // part of the address it's given, so that it can't be guessed
  int64_t until, filled;
  int64_t left;                                               // bytes it may send now
  Peer peers[PEERS];
  int next;                                                   // in the table
} Place;
static Place places[PLACES + 1];                              // 0: none
static int table[PLACES * 2], used;
static uint64_t carried;

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static uint32_t hash_of(uint32_t ip, uint16_t port) { return (uint32_t)(((uint64_t)ip << 16 | port) * 0x9e3779b97f4a7c15u >> 40) % (PLACES * 2); }
static int place_of(uint32_t ip, uint16_t port) { int i = table[hash_of(ip, port)]; while (i && (places[i].ip != ip || places[i].port != port)) i = places[i].next; return i; }
static void leave(int i) {
  int *at = &table[hash_of(places[i].ip, places[i].port)];
  while (*at != i) at = &places[*at].next;
  *at = places[i].next, places[i] = (Place){0}, used--;
}
static int enter(uint32_t ip, uint16_t port, int64_t t) {
  int free = 0, same = 0;
  for (int i = 1; i <= PLACES; i++) {
    if (places[i].port && places[i].until < t) leave(i);
    if (!places[i].port) free = free ? free : i; else same += places[i].ip == ip;
  }
  if (!free || same >= EACH) return 0;
  uint32_t h = hash_of(ip, port);
  uint16_t name;
  if (getentropy(&name, 2)) return 0;
  places[free] = (Place){.ip = ip, .port = port, .name = name | 1, .filled = t, .left = RATE, .next = table[h]};
  return used++, table[h] = free;
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }
static void put16(uint8_t *p, uint32_t n) { p[0] = (uint8_t)(n >> 8), p[1] = (uint8_t)n; }
static void put32(uint8_t *p, uint32_t n) { put16(p, n >> 16), put16(p + 2, n); }

typedef struct { uint8_t *at; size_t length; } Out;
static void begin(Out *o, uint8_t *room, int type, const uint8_t *id) { *o = (Out){room, 20}, put16(room, (uint32_t)type), put32(room + 4, COOKIE), memcpy(room + 8, id, 12); }
static uint8_t *more(Out *o, int name, size_t n) { uint8_t *at = o->at + o->length; put16(at, (uint32_t)name), put16(at + 2, (uint32_t)n), memset(at + 4 + (n & ~3ul), 0, 4), o->length += 4 + ((n + 3) & ~3ul); return at + 4; }
static void more_address(Out *o, int name, uint32_t ip, uint16_t port) { uint8_t *at = more(o, name, 8); at[0] = 0, at[1] = 1, put16(at + 2, port ^ COOKIE >> 16), put32(at + 4, ip ^ COOKIE); }

// SHA-1, only because a browser takes no answer without it.
static void sha1_block(uint32_t h[5], const uint8_t *p) {
  uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
#define TURN(x, n) ((x) << (n) | (x) >> (32 - (n)))
  for (int i = 0; i < 80; i++) {
    w[i] = i < 16 ? get32(p + 4 * i) : TURN(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t f = i < 20 ? ((b & c) | (~b & d)) + 0x5a827999u : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1u : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdcu : (b ^ c ^ d) + 0xca62c1d6u;
    uint32_t t = TURN(a, 5) + f + e + w[i];
    e = d, d = c, c = TURN(b, 30), b = a, a = t;
  }
  h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}
/** Of `n` bytes, up to 128, that come after a block already in `h`. */
static void sha1_rest(uint32_t h[5], const uint8_t *p, size_t n, uint8_t out[20]) {
  uint8_t last[192] = {0};
  memcpy(last, p, n), last[n] = 0x80;
  size_t all = (n + 9 + 63) & ~63ul;
  put32(last + all - 4, (uint32_t)(64 + n) * 8);
  for (size_t i = 0; i < all; i += 64) sha1_block(h, last + i);
  for (int i = 0; i < 5; i++) put32(out + 4 * i, h[i]);
}
/** The answer's proof, with what every "chat" has: MD5 of "chat:chat:chat", as the standard makes a key of a name, a realm and a password. */
static void prove(Out *o) {
  static const uint8_t KEY[16] = {0x2a, 0x2b, 0xa3, 0x08, 0xcf, 0x19, 0xe4, 0x93, 0x55, 0x90, 0xcc, 0x63, 0xec, 0xc0, 0x7b, 0xba};
  static uint32_t in[5], around[5];                           // the two halves after their first block, which is the same every time
  static const uint32_t FIRST[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
  if (!in[0]) {
    uint8_t a[64], b[64];
    memset(a, 0x36, 64), memset(b, 0x5c, 64);
    for (int i = 0; i < 16; i++) a[i] ^= KEY[i], b[i] ^= KEY[i];
    memcpy(in, FIRST, 20), memcpy(around, FIRST, 20), sha1_block(in, a), sha1_block(around, b);
  }
  uint32_t h[5];
  uint8_t half[20], proof[20];
  put16(o->at + 2, (uint32_t)(o->length + 24 - 20));
  memcpy(h, in, 20), sha1_rest(h, o->at, o->length, half);
  memcpy(h, around, 20), sha1_rest(h, half, 20, proof);
  memcpy(more(o, A_PROOF, 20), proof, 20);
}
static void end(Out *o) { put16(o->at + 2, (uint32_t)(o->length - 20)); }
// Addresses in 198.18.0.0/15, which nobody has: its two last numbers are the place.
static uint32_t address_of(int place) { return 0xc6120000u | (uint32_t)place; }
static int place_at(const uint8_t *a) {                       // of an XOR'd address; 0: none of ours
  uint32_t ip = get32(a + 4) ^ COOKIE;
  uint16_t port = (uint16_t)(get16(a + 2) ^ COOKIE >> 16);
  int i = (int)(ip & 0xffff);
  return a[1] == 1 && ip >> 16 == 0xc612 && i > 0 && i <= PLACES && places[i].port && places[i].name == port ? i : 0;
}
static Peer *peer_of(Place *p, int place) { for (int i = 0; i < PEERS; i++) if (p->peers[i].place == place && p->peers[i].secret == places[place].name) return &p->peers[i]; return NULL; }
static Peer *lets(Place *p, int place) {
  Peer *old = peer_of(p, place);
  for (int i = 0; !old && i < PEERS; i++) if (!p->peers[i].place || places[p->peers[i].place].name != p->peers[i].secret) p->peers[i] = (Peer){(uint16_t)place, 0, places[place].name}, old = &p->peers[i];
  return old;
}

// Bytes from one place to another, before which there's room for a head (36 bytes); where it goes and how long, 0: nowhere.
static size_t carry(int from, int to, uint8_t *data, size_t n, uint8_t **out, int64_t t) {
  Place *a = &places[from], *b = &places[to];
  Peer *back = to ? peer_of(b, from) : NULL;
  if (!back) return 0;                                        // it doesn't want to hear from there
  a->left += (t - a->filled) * RATE / 1000, a->filled = t;
  if (a->left > RATE) a->left = RATE;
  if (a->left < (int64_t)n) return 0;
  a->left -= (int64_t)n, carried += n;
  if (back->channel) return *out = data - 4, put16(data - 4, back->channel), put16(data - 2, (uint32_t)n), n + 4;
  uint8_t head[36], id[12] = {0};
  Out o;
  begin(&o, head, 0x10 | DATA, id), more_address(&o, A_PEER, address_of(from), a->name);
  put16(head + 32, A_DATA), put16(head + 34, (uint32_t)n), put16(head + 2, (uint32_t)(16 + ((n + 3) & ~3ul)));
  *out = data - 36, memcpy(*out, head, 36);
  while (n & 3) data[n++] = 0;
  return n + 36;
}

// What comes back, and to whom; 0: nothing. `in` has room before it and behind.
static size_t take(uint8_t *in, size_t n, struct sockaddr_in *who, uint8_t **out, uint8_t *room, int64_t t) {
  uint32_t ip = ntohl(who->sin_addr.s_addr);
  uint16_t port = ntohs(who->sin_port);
  int me = place_of(ip, port);
  if (me && places[me].until < t) leave(me), me = 0;
#define TO(i) (who->sin_addr.s_addr = htonl(places[i].ip), who->sin_port = htons(places[i].port))
  if (n >= 4 && in[0] >> 6 == 1) {                            // on a channel
    uint16_t channel = get16(in), length = get16(in + 2);
    if (!me || length > n - 4) return 0;
    for (int i = 0; i < PEERS; i++) {
      Peer *p = &places[me].peers[i];
      if (p->channel != channel || !p->place || places[p->place].name != p->secret) continue;
      size_t size = carry(me, p->place, in + 4, length, out, t);
      return size ? TO(p->place), size : 0;
    }
    return 0;
  }
  if (n < 20 || in[0] >> 6 || get32(in + 4) != COOKIE || get16(in + 2) + 20u > n) return 0;
  int type = get16(in), method = (type & 15) | (type >> 1 & 0x70), kind = (type >> 4 & 1) | (type >> 7 & 2);
  const uint8_t *peer = NULL, *lifetime = NULL, *transport = NULL, *number = NULL;
  uint8_t *data = NULL;
  size_t length = 0;
  bool proves = false;
  for (size_t at = 20, all = get16(in + 2) + 20u; at + 4 <= all;) {
    size_t name = get16(in + at), size = get16(in + at + 2);
    if (at + 4 + size > all) return 0;
    uint8_t *v = in + at + 4;
    if (name == A_PEER && size == 8) peer = v; else if (name == A_LIFETIME && size == 4) lifetime = v; else if (name == A_TRANSPORT && size == 4) transport = v;
    else if (name == A_NUMBER && size == 4) number = v; else if (name == A_DATA) data = v, length = size; else if (name == A_PROOF) proves = true;
    at += 4 + ((size + 3) & ~3ul);
  }
  if (kind == 1 && method == SEND) {
    int to = me && peer && data ? place_at(peer) : 0;
    size_t size = to ? carry(me, to, data, length, out, t) : 0;
    return size ? TO(to), size : 0;
  }
  if (kind) return 0;                                         // an answer to nothing we asked
  Out o;
  int bad = 0;
  uint32_t lasts = lifetime ? get32(lifetime) : LASTS;
  if (lasts > LASTS * 6) lasts = LASTS * 6;
  begin(&o, room, type | 0x100, in + 8), *out = room;
  if (method == BINDING) more_address(&o, A_MAPPED, ip, port);
  else if (method == ALLOCATE) {
    if (!proves) bad = 401;
    else if (!transport || transport[0] != IPPROTO_UDP) bad = 442;
    else if (!me && !(me = enter(ip, port, t))) bad = 486;
    else {
      if (lasts < LASTS) lasts = LASTS;
      places[me].until = t + lasts * 1000ll;
      more_address(&o, A_RELAYED, address_of(me), places[me].name), put32(more(&o, A_LIFETIME, 4), lasts), more_address(&o, A_MAPPED, ip, port);
    }
  } else if (!me) bad = 437;
  else if (method == REFRESH) {
    put32(more(&o, A_LIFETIME, 4), lasts);
    if (lasts) places[me].until = t + lasts * 1000ll; else leave(me);
  } else if (method == PERMIT || method == CHANNEL) {
    int to = peer ? place_at(peer) : 0;
    Peer *p = to ? lets(&places[me], to) : NULL;
    if (method == CHANNEL) {
      uint16_t channel = number ? get16(number) : 0;
      if (!p || channel < 0x4000 || channel > 0x4fff) bad = 400;
      else { for (int i = 0; i < PEERS; i++) if (places[me].peers[i].channel == channel) places[me].peers[i].channel = 0; p->channel = channel; }
    } else if (!p) bad = 403;                                 // somebody outside: not from here
  } else bad = 400;
  if (bad) begin(&o, room, type | 0x110, in + 8), put32(more(&o, A_ERROR, 4), (uint32_t)(bad / 100) << 8 | (uint32_t)(bad % 100));
  if (bad == 401) memcpy(more(&o, A_REALM, 4), "chat", 4), memcpy(more(&o, A_NONCE, 4), "chat", 4);
  if (proves) prove(&o);
  end(&o);
  return o.length;
}

static volatile sig_atomic_t stops;
static void stop(int s) { (void)s, stops = 1; }
int main(void) {
  const char *where = getenv("RELAY_LISTEN") ? getenv("RELAY_LISTEN") : "127.0.0.1:3478", *colon = strrchr(where, ':');
  char host[64];
  struct sockaddr_in me = {.sin_family = AF_INET};
  if (!colon || (size_t)(colon - where) >= sizeof host) return fprintf(stderr, "RELAY_LISTEN isn't an address and a port\n"), 1;
  snprintf(host, sizeof host, "%.*s", (int)(colon - where), where), me.sin_port = htons((uint16_t)atoi(colon + 1));
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (inet_pton(AF_INET, host, &me.sin_addr) != 1 || s < 0 || bind(s, (struct sockaddr *)&me, sizeof me)) return fprintf(stderr, "it can't listen at %s: %s\n", where, strerror(errno)), 1;
  setsockopt(s, SOL_SOCKET, SO_RCVBUF, &(int){1 << 22}, sizeof(int)), setsockopt(s, SOL_SOCKET, SO_SNDBUF, &(int){1 << 22}, sizeof(int));
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_sec = 1}, sizeof(struct timeval));
  struct sigaction act = {.sa_handler = stop};
  sigaction(SIGTERM, &act, NULL), sigaction(SIGINT, &act, NULL);
  fprintf(stderr, "Chat's relay listens at %s\n", where);
  static uint8_t in[AT_ONCE][40 + PACKET + 8], rooms[AT_ONCE][128];
  static struct sockaddr_in who[AT_ONCE];
  struct iovec from[AT_ONCE], to[AT_ONCE];
  while (!stops) {
#ifdef __linux__
    struct mmsghdr got[AT_ONCE] = {0}, sends[AT_ONCE] = {0};
    for (int i = 0; i < AT_ONCE; i++) from[i] = (struct iovec){in[i] + 40, PACKET}, got[i].msg_hdr = (struct msghdr){.msg_name = &who[i], .msg_namelen = sizeof who[i], .msg_iov = &from[i], .msg_iovlen = 1};
    int n = recvmmsg(s, got, AT_ONCE, MSG_WAITFORONE, NULL), count = 0;
    int64_t t = now();
    for (int i = 0; i < n; i++) {
      uint8_t *out;
      size_t size = take(in[i] + 40, got[i].msg_len, &who[i], &out, rooms[i], t);
      if (size) to[count] = (struct iovec){out, size}, sends[count].msg_hdr = (struct msghdr){.msg_name = &who[i], .msg_namelen = sizeof who[i], .msg_iov = &to[count], .msg_iovlen = 1}, count++;
    }
    for (int did = 0, k; did < count; did += k) if ((k = sendmmsg(s, sends + did, (unsigned)(count - did), 0)) <= 0) k = 1;   // one that doesn't go is lost, as on any network
#else
    socklen_t l = sizeof who[0];
    ssize_t n = recvfrom(s, in[0] + 40, PACKET, 0, (struct sockaddr *)&who[0], &l);
    uint8_t *out;
    size_t size = n > 0 ? take(in[0] + 40, (size_t)n, &who[0], &out, rooms[0], now()) : 0;
    if (size) sendto(s, out, size, 0, (struct sockaddr *)&who[0], sizeof who[0]);
    (void)from, (void)to;
#endif
  }
  fprintf(stderr, "%llu MB carried\n", (unsigned long long)(carried >> 20));
  return 0;
}
