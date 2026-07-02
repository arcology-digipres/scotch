/*
 * replay_escape124_enc.c -- encoder for Eidos/Acorn "Escape" video format 124.
 * See include/replay/replay_escape124_enc.h.
 *
 * Emits a frame the in-tree decoder (replay_escape124.c) reproduces exactly, using
 * the simplest correct subset of the format:
 *
 *  - one per-superblock codebook (the decoder's initial codebook index 0), so no
 *    codebook-switch bits are ever needed. Its depth is 4, giving 16 entries per
 *    superblock -- exactly one entry per macroblock slot. Entry (sb*16 + k) is the
 *    2x2 macroblock at slot k of superblock sb, so a plain 4-bit index k, offset by
 *    the decoder's `sb_index << 4`, addresses it.
 *  - the explicit-position pattern sub-mode for placement (leading bit = 1 -> go
 *    straight to the pattern path, sub = 1 -> "4-bit slot per macroblock"). This
 *    path never reads the main loop's 17-bit mask+continue field, so the decoder's
 *    dword look-ahead quirk cannot fire -- the bitstream stays simple and exact.
 *
 * A 124 macroblock is a 4-bit mask choosing between two RGB555 colours, so it holds
 * at most two distinct colours. Real 124 frames are built entirely from such
 * macroblocks and re-encode losslessly; an arbitrary source is quantised to the
 * least-squares best two colours per 2x2.
 */
#include "replay/replay_escape124_enc.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct ReplayEsc124Enc {
    int width, height;
    int sb_w, sb_h;
    unsigned num_sb;
};

/* Frame flags we emit: bit 16 enables the sub==1 explicit-position path, bit 18
 * resends the per-superblock codebook (decoder slot 0), and bit 23 satisfies the
 * 0x7800000 "frame has data" gate. */
#define ESC124_FLAGS 0x00850000u

/* ---- LSB-first bit writer (mirrors the decoder's gb_get) ------------------- */
typedef struct {
    uint8_t *buf;
    size_t cap;      /* bytes */
    size_t bitpos;   /* next bit to write */
    int ovf;         /* set once a write would exceed cap */
} PutBits;

static void pb_put(PutBits *pb, uint32_t v, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; i++) {
        size_t p = pb->bitpos + i;
        size_t byte = p >> 3;
        if (byte >= pb->cap) { pb->ovf = 1; continue; }
        if ((v >> i) & 1u)
            pb->buf[byte] |= (uint8_t)(1u << (p & 7));   /* buffer pre-zeroed */
    }
    pb->bitpos += n;
}
static void pb_put1(PutBits *pb, unsigned b) { pb_put(pb, b & 1u, 1); }

static void store_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* Fit a 2x2 macroblock (pixels TL,TR,BL,BR as RGB555) to the codec's model: a
 * 4-bit mask assigning each pixel to colour c0 or c1. For every partition the
 * best colour is the group's per-channel mean rounded to 5 bits (squared error is
 * separable), so we try all 16 masks and keep the least-error one. A <=2-colour
 * macroblock is reproduced exactly (the matching partition has zero error). */
static void fit_mb(const uint16_t px[4], unsigned *out_mask,
                   uint16_t *out_c0, uint16_t *out_c1)
{
    int pr[4], pg[4], pb_[4], j;
    unsigned m, best_mask = 0;
    long best_err = LONG_MAX;
    uint16_t best0 = 0, best1 = 0;

    for (j = 0; j < 4; j++) {
        unsigned p = px[j] & 0x7fffu;
        pr[j] = (int)((p >> 10) & 31u);
        pg[j] = (int)((p >> 5) & 31u);
        pb_[j] = (int)(p & 31u);
    }
    for (m = 0; m < 16; m++) {
        int s0r = 0, s0g = 0, s0b = 0, n0 = 0;
        int s1r = 0, s1g = 0, s1b = 0, n1 = 0;
        int c0r, c0g, c0b, c1r, c1g, c1b;
        long err = 0;
        for (j = 0; j < 4; j++) {
            if ((m >> j) & 1u) { s1r += pr[j]; s1g += pg[j]; s1b += pb_[j]; n1++; }
            else               { s0r += pr[j]; s0g += pg[j]; s0b += pb_[j]; n0++; }
        }
        c0r = n0 ? (s0r + n0 / 2) / n0 : 0; c0g = n0 ? (s0g + n0 / 2) / n0 : 0;
        c0b = n0 ? (s0b + n0 / 2) / n0 : 0;
        c1r = n1 ? (s1r + n1 / 2) / n1 : 0; c1g = n1 ? (s1g + n1 / 2) / n1 : 0;
        c1b = n1 ? (s1b + n1 / 2) / n1 : 0;
        for (j = 0; j < 4; j++) {
            int cr, cg, cb;
            if ((m >> j) & 1u) { cr = c1r; cg = c1g; cb = c1b; }
            else               { cr = c0r; cg = c0g; cb = c0b; }
            err += (long)((pr[j]-cr)*(pr[j]-cr) + (pg[j]-cg)*(pg[j]-cg)
                        + (pb_[j]-cb)*(pb_[j]-cb));
        }
        if (err < best_err) {
            best_err = err; best_mask = m;
            best0 = (uint16_t)(((unsigned)c0r << 10) | ((unsigned)c0g << 5) | (unsigned)c0b);
            best1 = (uint16_t)(((unsigned)c1r << 10) | ((unsigned)c1g << 5) | (unsigned)c1b);
        }
    }
    *out_mask = best_mask; *out_c0 = best0; *out_c1 = best1;
}

/* Gather the four RGB555 pixels of macroblock slot k in superblock sb. */
static void gather_mb(const ReplayEsc124Enc *e, const uint16_t *px,
                      unsigned sb, unsigned k, uint16_t out[4])
{
    unsigned sx = (sb % (unsigned)e->sb_w) * 8u;
    unsigned sy = (sb / (unsigned)e->sb_w) * 8u;
    unsigned x = sx + 2u * (k & 3u);
    unsigned y = sy + 2u * (k >> 2);
    size_t row = (size_t)y * (size_t)e->width + (size_t)x;
    out[0] = px[row];                                   /* TL */
    out[1] = px[row + 1];                               /* TR */
    out[2] = px[row + (size_t)e->width];                /* BL */
    out[3] = px[row + (size_t)e->width + 1];            /* BR */
}

/* ---- public API ----------------------------------------------------------- */
ReplayEsc124Enc *replay_esc124enc_open(unsigned width, unsigned height)
{
    ReplayEsc124Enc *e;
    if (width == 0 || height == 0 || (width % 8) || (height % 8))
        return NULL;
    e = calloc(1, sizeof *e);
    if (e == NULL)
        return NULL;
    e->width = (int)width; e->height = (int)height;
    e->sb_w = (int)(width / 8); e->sb_h = (int)(height / 8);
    e->num_sb = (unsigned)e->sb_w * (unsigned)e->sb_h;
    return e;
}

void replay_esc124enc_close(ReplayEsc124Enc *e) { free(e); }

size_t replay_esc124enc_frame_rgb555(ReplayEsc124Enc *e, const uint16_t *px,
                                     uint8_t *out, size_t cap)
{
    PutBits pb;
    unsigned sb, k;
    size_t total;

    if (e == NULL || px == NULL || out == NULL || cap < 8)
        return 0;
    memset(out, 0, cap);                 /* pb_put only sets 1-bits */
    pb.buf = out; pb.cap = cap; pb.bitpos = 64; pb.ovf = 0;   /* after 8-byte header */

    /* Codebook resend (decoder slot 0): depth 4, then num_sb*16 entries in
     * sb-major / slot-minor order so entry (sb*16 + k) is superblock sb's slot k. */
    pb_put(&pb, 4, 4);
    for (sb = 0; sb < e->num_sb; sb++)
        for (k = 0; k < 16; k++) {
            uint16_t mb[4];
            unsigned mask;
            uint16_t c0, c1;
            gather_mb(e, px, sb, k, mb);
            fit_mb(mb, &mask, &c0, &c1);
            pb_put(&pb, mask, 4);
            pb_put(&pb, c0 & 0x7fffu, 15);
            pb_put(&pb, c1 & 0x7fffu, 15);
        }

    /* Placement: every superblock coded (no skips), each via the explicit-position
     * sub-mode -- for k = 0..15 place codebook entry k at slot k. */
    for (sb = 0; sb < e->num_sb; sb++) {
        pb_put1(&pb, 0);                 /* skip count = 0 (code this superblock) */
        pb_put1(&pb, 1);                 /* leading bit -> pattern path */
        pb_put1(&pb, 1);                 /* sub = 1 (explicit 4-bit positions) */
        for (k = 0; k < 16; k++) {
            pb_put1(&pb, 0);             /* loop bit 0 -> another macroblock */
            pb_put1(&pb, 0);             /* macroblock: no codebook switch (stay 0) */
            pb_put(&pb, k, 4);           /* index (depth 4) -> block (sb<<4)+k */
            pb_put(&pb, k, 4);           /* target slot k */
        }
        pb_put1(&pb, 1);                 /* loop bit 1 -> end this superblock */
    }

    if (pb.ovf)
        return 0;
    total = 8 + (pb.bitpos - 64 + 7) / 8;
    if (total > cap)
        return 0;
    store_le32(out, ESC124_FLAGS);
    store_le32(out + 4, (uint32_t)total);
    return total;
}

size_t replay_esc124enc_frame_rgb(ReplayEsc124Enc *e, const uint8_t *rgb,
                                  uint8_t *out, size_t cap)
{
    uint16_t *px;
    size_t n, i, ret;

    if (e == NULL || rgb == NULL)
        return 0;
    n = (size_t)e->width * (size_t)e->height;
    px = malloc(n * sizeof(uint16_t));
    if (px == NULL)
        return 0;
    for (i = 0; i < n; i++) {
        unsigned r = rgb[i*3] >> 3, g = rgb[i*3 + 1] >> 3, b = rgb[i*3 + 2] >> 3;
        px[i] = (uint16_t)((r << 10) | (g << 5) | b);
    }
    ret = replay_esc124enc_frame_rgb555(e, px, out, cap);
    free(px);
    return ret;
}
