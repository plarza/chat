// A picture's BlurHash (blurha.sh): a blur of it in some 30 letters, sent with the picture.

#include "../sdk/include/chat_engine.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char DIGITS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";
static char *digits(char *out, uint32_t n, int count) {
  for (int i = count; i-- > 0; n /= 83) out[i] = DIGITS[n % 83];
  return out + count;
}
static float linear(uint8_t v) { float x = (float)v / 255; return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f); }
static uint32_t srgb(float v) {
  v = v < 0 ? 0 : v > 1 ? 1 : v;
  return (uint32_t)((v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f) * 255 + 0.5f);
}

// Of a small copy, 32 pixels across at most: four bytes a pixel, the last unread.
bool chat_blurhash(const uint8_t *rgba, uint32_t w, uint32_t h, char out[static 128]) {
  if (!rgba || !w || !h || w > 256 || h > 256) return false;
  int across = w >= h ? 4 : 3, down = w >= h ? 3 : 4, count = 0;  // more detail along the longer side
  float factors[12][3];
  float *light = malloc(sizeof(float) * 3 * w * h);
  if (!light) return false;
  for (size_t i = 0; i < (size_t)w * h; i++) for (int c = 0; c < 3; c++) light[i * 3 + (size_t)c] = linear(rgba[i * 4 + (size_t)c]);
  for (int j = 0; j < down; j++) for (int i = 0; i < across; i++, count++) {
    float sum[3] = {0};
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
      float basis = cosf((float)M_PI * (float)i * (float)x / (float)w) * cosf((float)M_PI * (float)j * (float)y / (float)h);
      for (int c = 0; c < 3; c++) sum[c] += basis * light[((size_t)y * w + x) * 3 + (size_t)c];
    }
    float scale = (i + j ? 2.0f : 1.0f) / (float)(w * h);
    for (int c = 0; c < 3; c++) factors[count][c] = sum[c] * scale;
  }
  free(light);
  char *at = digits(out, (uint32_t)(across - 1 + (down - 1) * 9), 1);
  float most = 0;
  for (int i = 1; i < count; i++) for (int c = 0; c < 3; c++) most = fmaxf(most, fabsf(factors[i][c]));
  float step = fminf(fmaxf(floorf(most * 166 - 0.5f), 0), 82);
  at = digits(at, (uint32_t)step, 1);
  at = digits(at, srgb(factors[0][0]) << 16 | srgb(factors[0][1]) << 8 | srgb(factors[0][2]), 4);
  most = (step + 1) / 166;
  for (int i = 1; i < count; i++) {
    uint32_t n = 0;
    for (int c = 0; c < 3; c++) n = n * 19 + (uint32_t)fminf(fmaxf(floorf(copysignf(sqrtf(fabsf(factors[i][c] / most)), factors[i][c]) * 9 + 9.5f), 0), 18);
    at = digits(at, n, 2);
  }
  *at = 0;
  return true;
}
