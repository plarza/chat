// A QR code of bytes (ISO/IEC 18004), as verifying shows it: up to version 16, error correction L.
#include "yours.h"
#include <stdlib.h>

enum { MOST = 16, ALL = 1024 };                               // versions; codewords of the largest, 733
static const uint8_t check_words[MOST] = {7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24}, block_count[MOST] = {1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6};

typedef struct { int side; uint8_t dark[QR_SIDE][QR_SIDE], fixed[QR_SIDE][QR_SIDE]; } Code;

static int codewords(int v) {                                  // data and check, once the patterns have their room
  int squares = (16 * v + 128) * v + 64, marks = v / 7 + 2;
  if (v >= 2) squares -= (25 * marks - 10) * marks - 55;
  if (v >= 7) squares -= 36;
  return squares / 8;
}
static int datawords(int v) { return codewords(v) - check_words[v - 1] * block_count[v - 1]; }

// ---- its error correction: Reed and Solomon's, over 256 with 0x11d
static uint8_t times(uint8_t a, uint8_t b) {
  int z = 0;
  for (int i = 7; i >= 0; i--) z = (z << 1) ^ ((z >> 7) * 0x11d), z ^= (b >> i & 1) * a;
  return (uint8_t)z;
}
static void divisor(int degree, uint8_t *out) {
  memset(out, 0, (size_t)degree);
  out[degree - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; i++, root = times(root, 2))
    for (int j = 0; j < degree; j++) out[j] = times(out[j], root) ^ (j + 1 < degree ? out[j + 1] : 0);
}
static void remainder_of(const uint8_t *data, int n, const uint8_t *by, int degree, uint8_t *out) {
  memset(out, 0, (size_t)degree);
  for (int i = 0; i < n; i++) {
    uint8_t factor = data[i] ^ out[0];
    memmove(out, out + 1, (size_t)degree - 1);
    out[degree - 1] = 0;
    for (int j = 0; j < degree; j++) out[j] ^= times(by[j], factor);
  }
}

// ---- its patterns
static void put(Code *c, int x, int y, bool dark) {
  if (x < 0 || y < 0 || x >= c->side || y >= c->side) return;
  c->dark[y][x] = dark;
  c->fixed[y][x] = true;
}
static int ring(int dx, int dy) { return abs(dx) > abs(dy) ? abs(dx) : abs(dy); }
static void corner(Code *c, int x, int y) {
  for (int dy = -4; dy <= 4; dy++)
    for (int dx = -4; dx <= 4; dx++) put(c, x + dx, y + dy, ring(dx, dy) != 2 && ring(dx, dy) != 4);
}
static void format(Code *c, int mask) {                       // L is 1
  int data = 1 << 3 | mask, rest = data, s = c->side;
  for (int i = 0; i < 10; i++) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
  int bits = (data << 10 | rest) ^ 0x5412;
#define BIT(i) (bits >> (i) & 1)
  for (int i = 0; i <= 5; i++) put(c, 8, i, BIT(i));
  put(c, 8, 7, BIT(6));
  put(c, 8, 8, BIT(7));
  put(c, 7, 8, BIT(8));
  for (int i = 9; i < 15; i++) put(c, 14 - i, 8, BIT(i));
  for (int i = 0; i < 8; i++) put(c, s - 1 - i, 8, BIT(i));
  for (int i = 8; i < 15; i++) put(c, 8, s - 15 + i, BIT(i));
  put(c, 8, s - 8, true);
#undef BIT
}
static void patterns(Code *c, int v) {
  int s = c->side;
  for (int i = 0; i < s; i++) put(c, 6, i, i % 2 == 0), put(c, i, 6, i % 2 == 0);
  corner(c, 3, 3);
  corner(c, s - 4, 3);
  corner(c, 3, s - 4);
  if (v >= 2) {
    int n = v / 7 + 2, step = (v * 8 + n * 3 + 5) / (n * 4 - 4) * 2, at[8] = {6};
    for (int i = n - 1, x = s - 7; i >= 1; i--, x -= step) at[i] = x;
    for (int i = 0; i < n; i++)
      for (int j = 0; j < n; j++)
        if (!((!i && !j) || (!i && j == n - 1) || (i == n - 1 && !j)))
          for (int dy = -2; dy <= 2; dy++)
            for (int dx = -2; dx <= 2; dx++) put(c, at[i] + dx, at[j] + dy, ring(dx, dy) != 1);
  }
  format(c, 0);                                               // its room; what it says comes with the mask
  if (v < 7) return;
  int rest = v;
  for (int i = 0; i < 12; i++) rest = (rest << 1) ^ ((rest >> 11) * 0x1f25);
  int bits = v << 12 | rest;
  for (int i = 0; i < 18; i++) put(c, s - 11 + i % 3, i / 3, bits >> i & 1), put(c, i / 3, s - 11 + i % 3, bits >> i & 1);
}

// ---- of eight masks, the one a camera has least trouble with
static bool masked(int mask, int x, int y) {
  switch (mask) {
  case 0: return (x + y) % 2 == 0;
  case 1: return y % 2 == 0;
  case 2: return x % 3 == 0;
  case 3: return (x + y) % 3 == 0;
  case 4: return (x / 3 + y / 2) % 2 == 0;
  case 5: return x * y % 2 + x * y % 3 == 0;
  case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
  default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
  }
}
static void lay(Code *c, int mask) {
  for (int y = 0; y < c->side; y++)
    for (int x = 0; x < c->side; x++)
      if (!c->fixed[y][x]) c->dark[y][x] ^= masked(mask, x, y);
}
static int trouble(const Code *c) {
  int s = c->side, sum = 0, dark = 0;
  for (int way = 0; way < 2; way++)
    for (int a = 0; a < s; a++) {
      int run = 0, was = -1;
      uint32_t last = 0;
      for (int b = 0; b < s + 4; b++) {                       // light goes on beyond its edge
        int on = b < s ? way ? c->dark[b][a] : c->dark[a][b] : 0;
        if (b < s) {
          run = on == was ? run + 1 : 1;
          was = on;
          sum += run == 5 ? 3 : run > 5;
        }
        last = (last << 1 | (uint32_t)on) & 0x7ff;
        if ((b >= 6 && last == 0x05d) || (b >= 10 && last == 0x5d0)) sum += 40;   // what looks like a corner
      }
    }
  for (int y = 0; y < s; y++)
    for (int x = 0; x < s; x++) {
      int on = c->dark[y][x];
      dark += on;
      if (x + 1 < s && y + 1 < s && on == c->dark[y][x + 1] && on == c->dark[y + 1][x] && on == c->dark[y + 1][x + 1]) sum += 3;
    }
  return sum + abs(dark * 20 - s * s * 10) / (s * s) * 10;
}

int qr_make(const uint8_t *bytes, int count, uint8_t out[static QR_SIDE * QR_SIDE]) {
  int v = 1;
  while (v <= MOST && count + (v < 10 ? 2 : 3) > datawords(v)) v++;   // four bits for the kind, eight or sixteen for how many, four to end
  if (count < 1 || v > MOST) return 0;
  uint8_t data[ALL] = {}, all[ALL] = {}, by[32], check[8][32];
  int room = datawords(v), total = codewords(v), blocks = block_count[v - 1], degree = check_words[v - 1], bit = 0;
#define ADD(value, n) for (int i_ = (n); i_--; bit++) data[bit >> 3] |= (uint8_t)(((value) >> i_ & 1) << (7 - (bit & 7)))
  ADD(4, 4);
  ADD(count, v < 10 ? 8 : 16);
  for (int i = 0; i < count; i++) ADD(bytes[i], 8);
#undef ADD
  for (int i = (bit + 7) / 8, pad = 0; i < room; i++, pad++) data[i] = pad & 1 ? 0x11 : 0xec;

  // In blocks of which the last ones are one longer, one word of each after the other.
  int shorter = blocks - total % blocks, each = total / blocks - degree, n = 0;
  divisor(degree, by);
#define FROM(b) (data + (b) * each + ((b) > shorter ? (b) - shorter : 0))
  for (int b = 0; b < blocks; b++) remainder_of(FROM(b), each + (b >= shorter), by, degree, check[b]);
  for (int i = 0; i <= each; i++)
    for (int b = 0; b < blocks; b++)
      if (i < each || b >= shorter) all[n++] = FROM(b)[i];
  for (int i = 0; i < degree; i++)
    for (int b = 0; b < blocks; b++) all[n++] = check[b][i];
#undef FROM

  Code c = {.side = v * 4 + 17};
  patterns(&c, v);
  int at = 0;
  for (int right = c.side - 1; right >= 1; right -= 2) {      // up and down, two columns at a time, past the one that is a pattern
    if (right == 6) right = 5;
    for (int i = 0; i < c.side; i++)
      for (int j = 0; j < 2; j++) {
        int x = right - j, y = (right + 1) & 2 ? i : c.side - 1 - i;
        if (c.fixed[y][x] || at >= total * 8) continue;
        c.dark[y][x] = all[at >> 3] >> (7 - (at & 7)) & 1;
        at++;
      }
  }
  int best = 0, least = INT32_MAX;
  for (int m = 0; m < 8; m++) {
    lay(&c, m);
    format(&c, m);
    int t = trouble(&c);
    if (t < least) least = t, best = m;
    lay(&c, m);
  }
  lay(&c, best);
  format(&c, best);
  for (int y = 0; y < c.side; y++) memcpy(out + y * c.side, c.dark[y], (size_t)c.side);
  return c.side;
}
