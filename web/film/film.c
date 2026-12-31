// Our AV1 encoder as a module of its own (av1.worker.ts has it): one stretch of a film in, its pictures out. FTLC builds it, web/film/make.sh.
#include <stdlib.h>
#include <string.h>

#include "av1/av1.h"
#include "film/mp4.h"
#define JS(name) __attribute__((export_name(#name))) name

// What base.c has, without all else that is in it.
void aza_add(AzaBuf *b, AzaStr s) {
  if (b->length + s.length > b->room) b->at = realloc(b->at, b->room = (b->length + s.length) * 2);
  memcpy(b->at + b->length, s.at, s.length), b->length += s.length;
}
void aza_add_byte(AzaBuf *b, uint8_t v) { aza_add(b, aza_bytes(&v, 1)); }
void aza_clear(AzaBuf *b) { b->length = 0; }
void aza_free(AzaBuf *b) { free(b->at), *b = (AzaBuf){0}; }

static Av1 *encoder;
static Av1How how;
static Av1Unit unit;
static AzaBuf config;
void *JS(room)(uint32_t size) { return malloc(size); }
void JS(start)(int wide, int high, int rate, int per, int quality, int effort, int matrix, int full) {
  if (encoder) av1_free(encoder);
  how = (Av1How){.wide = wide, .high = high, .rate = (uint32_t)rate, .per = (uint32_t)per, .quality = quality, .effort = effort, .key_each = 127, .matrix = (uint8_t)matrix, .full_range = full};
  encoder = av1_new(&how);
}
void JS(pace)(int quality, int effort) { av1_set(encoder, quality, effort); }
// `step`: 2: u and v lie together, after y; 1: one after the other. Strides in bytes.
void JS(give)(const uint8_t *y, const uint8_t *u, const uint8_t *v, int ys, int uvs, int step, int deep, int number) { av1_give(encoder, (const void *const[3]){y, u, v}, (const int[3]){ys, uvs, uvs}, deep, step, number); }
void JS(stop)(void) { av1_end(encoder); }
int JS(take)(int wait) { return av1_take(encoder, &unit, wait) ? (int)unit.bytes.length : 0; }
const char *JS(taken)(void) { return unit.bytes.at; }
int JS(is_key)(void) { return unit.key; }
int JS(settings)(void) { uint8_t head[64]; aza_clear(&config), film_av1_config(&config, aza_bytes(head, av1_head(&how, head))); return (int)config.length; }   // what `av1C` holds
const char *JS(settings_at)(void) { return config.at; }
