#include "qr_read.h"
#include <stdbool.h>

typedef struct { const uint8_t *at; size_t bits, next; bool past; } Bits;
static uint32_t take(Bits *b, int n) {
  if (b->next + (size_t)n > b->bits) return b->past = true, 0;
  uint32_t v = 0;
  for (; n; n--, b->next++) v = v << 1 | (b->at[b->next / 8] >> (7 - b->next % 8) & 1);
  return v;
}

size_t qr_read(const uint8_t *payload, size_t length, int version, uint8_t *out, size_t size) {
  static const char letters[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
  if (version < 1 || version > 40) return 0;
  int large = version < 10 ? 0 : version < 27 ? 1 : 2;        // how long a count is hangs on it
  Bits b = {payload, length * 8, 0, false};
  size_t n = 0;
#define PUT(byte) do { if (n < size) out[n] = (uint8_t)(byte); n++; } while (0)
  while (b.bits - b.next >= 4) {
    uint32_t mode = take(&b, 4);
    if (mode == 0) break;                                     // the end
    if (mode == 7) {                                          // which alphabet its letters are of: they are taken as they are
      uint32_t first = take(&b, 8);
      take(&b, first < 128 ? 0 : first < 192 ? 8 : 16);
    } else if (mode == 1) {                                   // figures, three in ten bits
      uint32_t count = take(&b, (const int[]){10, 12, 14}[large]);
      while (count && !b.past) {
        int k = count >= 3 ? 3 : (int)count;
        uint32_t v = take(&b, (const int[]){0, 4, 7, 10}[k]);
        if (b.past || v >= (const uint32_t[]){1, 10, 100, 1000}[k]) return 0;
        if (k == 3) PUT('0' + v / 100);
        if (k >= 2) PUT('0' + v / 10 % 10);
        PUT('0' + v % 10);
        count -= (uint32_t)k;
      }
    } else if (mode == 2) {                                   // capitals, two in eleven
      uint32_t count = take(&b, (const int[]){9, 11, 13}[large]);
      for (; count >= 2 && !b.past; count -= 2) {
        uint32_t v = take(&b, 11);
        if (v >= 45 * 45) return 0;
        PUT(letters[v / 45]);
        PUT(letters[v % 45]);
      }
      if (count && !b.past) {
        uint32_t v = take(&b, 6);
        if (v >= 45) return 0;
        PUT(letters[v]);
      }
    } else if (mode == 4) {
      for (uint32_t count = take(&b, large ? 16 : 8); count && !b.past; count--) {
        uint32_t v = take(&b, 8);
        if (!b.past) PUT(v);
      }
    } else return 0;                                          // kanji, or in several codes: nothing of ours
    if (b.past) return 0;
  }
#undef PUT
  return n <= size ? n : 0;
}

#ifdef TEST_QR_READ
// Each kind by hand, and then whatever comes: clang -std=gnu23 -fsanitize=address,undefined -DTEST_QR_READ host/qr_read.c
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t made[256];
static size_t bits;
static void put(uint32_t v, int n) {
  while (n--) made[bits / 8] |= (uint8_t)((v >> n & 1) << (7 - bits % 8)), bits++;
}
static void begin(void) { memset(made, 0, sizeof made), bits = 0; }
int main(void) {
  uint8_t out[256];
  const uint8_t matrix[] = "MATRIX\x02\x01\x00\x0c$abc\xff\x00\x80";
  begin(), put(4, 4), put(sizeof matrix, 8);
  for (size_t i = 0; i < sizeof matrix; i++) put(matrix[i], 8);
  put(0, 4);
  assert(qr_read(made, sizeof made, 9, out, sizeof out) == sizeof matrix && !memcmp(out, matrix, sizeof matrix));
  assert(qr_read(made, 4, 9, out, sizeof out) == 0);          // cut off
  assert(qr_read(made, sizeof made, 9, out, 8) == 0);         // no room for it
  begin(), put(4, 4), put(2, 16), put('h', 8), put('i', 8);   // from version 10 on a count is longer
  assert(qr_read(made, (bits + 7) / 8, 10, out, sizeof out) == 2 && !memcmp(out, "hi", 2));
  begin(), put(1, 4), put(8, 10), put(12, 10), put(345, 10), put(67, 7), put(2, 4), put(5, 9), put(10 * 45 + 11, 11), put(44 * 45 + 36, 11), put(38, 6), put(0, 4);
  assert(qr_read(made, sizeof made, 1, out, sizeof out) == 13 && !memcmp(out, "01234567AB: %", 13));
  begin(), put(7, 4), put(26, 8), put(4, 4), put(1, 8), put('x', 8);
  assert(qr_read(made, (bits + 7) / 8, 5, out, sizeof out) == 1 && *out == 'x');
  srandom(1);
  for (int i = 0; i < 1 << 18; i++) {
    size_t n = (size_t)random() % 64;
    uint8_t *some = malloc(n);
    for (size_t k = 0; k < n; k++) some[k] = (uint8_t)random();
    if (n) some[0] = (uint8_t)((const uint8_t[]){0x10, 0x20, 0x40, 0x70}[random() % 4] | (some[0] & 15));
    qr_read(some, n, 1 + (int)(random() % 40), out, 1 + (size_t)random() % sizeof out);
    free(some);
  }
  puts("qr_read: good");
}
#endif
