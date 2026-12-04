// SVT-AV1 for the web app: a few calls around its encoder, as src/lib/client/svtav1.ts uses them.
// The same settings as the iPhone's VideoEncoding.swift: 10-bit 4:2:0, BT.709.
#include <emscripten/emscripten.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "EbSvtAv1Enc.h"

typedef struct {
    EbComponentType *handle;
    EbBufferHeaderType *held; // the last packet given out, released on the next call
    int width, height;
} Enc;

static int set(EbSvtAv1EncConfiguration *config, const char *name, const char *value) {
    if (svt_av1_enc_parse_parameter(config, name, value) != EB_ErrorNone) {
        fprintf(stderr, "svtav1: parameter %s=%s\n", name, value);
        return 0;
    }
    return 1;
}

static void release(Enc *e) {
    if (e->held) {
        svt_av1_enc_release_out_buffer(&e->held);
        e->held = NULL;
    }
}

/// An encoder for `width`×`height` at `fps_num`/`fps_den`, or null. `threads`: SVT-AV1's level of parallelism.
EMSCRIPTEN_KEEPALIVE Enc *enc_open(int width, int height, int fps_num, int fps_den, int keyint, int threads) {
    EbSvtAv1EncConfiguration config;
    EbComponentType *h = NULL;
    if (svt_av1_enc_init_handle(&h, &config) != EB_ErrorNone || !h) return NULL;
    char v[32];
    int ok = 1;
#define S(name, ...) (snprintf(v, sizeof v, __VA_ARGS__), ok = ok && set(&config, name, v))
    S("width", "%d", width);
    S("height", "%d", height);
    S("fps-num", "%d", fps_num);
    S("fps-denom", "%d", fps_den);
    S("keyint", "%d", keyint);
    S("lp", "%d", threads);
    S("preset", "9");
    S("tune", "0");
    S("crf", "35");
    S("input-depth", "10");
    S("color-primaries", "bt709");
    S("transfer-characteristics", "bt709");
    S("matrix-coefficients", "bt709");
    S("color-range", "studio");
#undef S
    if (!ok || svt_av1_enc_set_parameter(h, &config) != EB_ErrorNone || svt_av1_enc_init(h) != EB_ErrorNone) {
        svt_av1_enc_deinit_handle(h);
        return NULL;
    }
    Enc *e = calloc(1, sizeof *e);
    e->handle = h;
    e->width = width;
    e->height = height;
    return e;
}

/// The stream's sequence header OBU into `out` (up to `cap` bytes): its length, or -1.
EMSCRIPTEN_KEEPALIVE int enc_header(Enc *e, uint8_t *out, int cap) {
    EbBufferHeaderType *header = NULL;
    if (svt_av1_enc_stream_header(e->handle, &header) != EB_ErrorNone || !header) return -1;
    int n = (int)header->n_filled_len;
    if (n > cap) n = -1;
    else memcpy(out, header->p_buffer, n);
    svt_av1_enc_stream_header_release(header);
    return n;
}

/// A picture, as three planes of 10-bit samples (in the low end of 16), at `pts` (microseconds).
EMSCRIPTEN_KEEPALIVE int enc_send(Enc *e, uint16_t *y, uint16_t *u, uint16_t *v, double pts) {
    EbSvtIOFormat io = {0};
    io.luma = (uint8_t *)y;
    io.cb = (uint8_t *)u;
    io.cr = (uint8_t *)v;
    io.y_stride = e->width;
    io.cb_stride = e->width / 2;
    io.cr_stride = e->width / 2;
    EbBufferHeaderType buffer = {0};
    buffer.size = sizeof buffer;
    buffer.p_buffer = (uint8_t *)&io;
    buffer.n_filled_len = e->width * e->height * 3;
    buffer.pts = (int64_t)pts;
    buffer.pic_type = EB_AV1_INVALID_PICTURE;
    EbErrorType r = svt_av1_enc_send_picture(e->handle, &buffer);
    return r == EB_ErrorNone || r == EB_NoErrorFrameSkipped;
}

/// No more pictures.
EMSCRIPTEN_KEEPALIVE int enc_finish(Enc *e) {
    EbBufferHeaderType buffer = {0};
    buffer.size = sizeof buffer;
    buffer.flags = EB_BUFFERFLAG_EOS;
    buffer.pic_type = EB_AV1_INVALID_PICTURE;
    return svt_av1_enc_send_picture(e->handle, &buffer) == EB_ErrorNone;
}

/// The next packet (`wait`: until there is one), described in `info` as
/// [data pointer, length, pts (low 32), pts (high 32), key, end of stream]: 1, or 0 when none is
/// ready yet, or -1 on failure. The data stays valid until the next call.
EMSCRIPTEN_KEEPALIVE int enc_packet(Enc *e, int wait, int32_t *info) {
    release(e);
    EbBufferHeaderType *p = NULL;
    EbErrorType r = svt_av1_enc_get_packet(e->handle, &p, wait ? 1 : 0);
    if (r == EB_NoErrorEmptyQueue) return 0;
    if (r != EB_ErrorNone || !p) return -1;
    e->held = p;
    info[0] = (int32_t)(intptr_t)p->p_buffer;
    info[1] = (int32_t)p->n_filled_len;
    info[2] = (int32_t)(p->pts & 0xffffffff);
    info[3] = (int32_t)(p->pts >> 32);
    info[4] = p->pic_type == EB_AV1_KEY_PICTURE || p->pic_type == EB_AV1_INTRA_ONLY_PICTURE;
    info[5] = (p->flags & EB_BUFFERFLAG_EOS) != 0;
    return 1;
}

EMSCRIPTEN_KEEPALIVE void enc_close(Enc *e) {
    if (!e) return;
    release(e);
    svt_av1_enc_deinit(e->handle);
    svt_av1_enc_deinit_handle(e->handle);
    free(e);
}
