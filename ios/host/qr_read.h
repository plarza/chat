// The bytes in a QR code, out of what the camera gives when it has put the errors right: "MATRIX\x02…" is no text, and as a text iOS doesn't give it.
#pragma once
#include <stddef.h>
#include <stdint.h>
// `payload`: its data codewords; `version` 1 to 40. How many bytes there are, at most `size` of them written; 0 when it isn't one that can be read.
size_t qr_read(const uint8_t *payload, size_t length, int version, uint8_t *out, size_t size);
