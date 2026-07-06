/*
 * replay_escape124_enc.c -- encoder for Eidos/Acorn "Escape" video format 124.
 * See include/replay/replay_escape124_enc.h.
 *
 * Emits frames the in-tree decoder (replay_escape124.c) reproduces exactly, using
 * a small, correct, quirk-free subset of the format:
 *
 *  - a single global codebook (decoder slot 2) of the *distinct* macroblocks this
 *    frame references, deduplicated so a colour used all over the picture costs one
 *    entry. The decoder starts at codebook index 0, so the frame's first macroblock
 *    switches 0->2 once (transition bit); every later one stays on 2.
 *  - placement via the pattern path's sub==0 "compact mask" mode with selector 0xf,
 *    which hits pattern_delta()'s default 0xffff for free (no mask bits), placing
 *    all 16 macroblock slots in order. Like the other pattern path it is read with
 *    idx_crossed = NULL, so the decoder's main-loop dword look-ahead quirk cannot
 *    fire and the bitstream stays exact.
 *  - inter-frame skips: superblocks whose reconstruction is unchanged from the
 *    previous frame are run-length skipped (the codec's skip VLC). We track the
 *    exact reconstruction the decoder holds, so a skip is emitted only when it is
 *    bit-identical -- skips never change the output, they only shrink it.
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

/* A fitted macroblock: a 4-bit mask selecting between two RGB555 colours. */
typedef struct { uint8_t mask; uint16_t c0, c1; } MBEnt;

struct ReplayEsc124Enc {
    int width, height;
    int sb_w, sb_h;
    unsigned num_sb;

    uint16_t *recon;      /* width*height RGB555 the decoder currently holds */
    int have_prev;        /* false before the first frame (recon is all zero) */

    /* per-frame scratch, sized once at open */
    MBEnt   *fits;        /* num_sb*16 fitted macroblocks (canonical) */
    uint32_t *mbidx;      /* num_sb*16 codebook index per (sb,k) */
    uint8_t  *coded;      /* num_sb: was this superblock coded this frame? */
    MBEnt   *cbook;       /* codebook being built (<= num_sb*16 entries) */
    uint64_t *hkey;       /* dedup hash: canonical key, or HEMPTY */
    uint32_t *hval;       /* dedup hash: codebook index for that key */
    size_t    hcap;       /* hash capacity (power of two) */
};

/* Frame flags: bit 19 resends the global codebook (decoder slot 2) and bit 23
 * satisfies the 0x7800000 "frame has data" gate. (The sub==0 placement path needs
 * no other flag.) A frame with nothing to code uses flags 0 -- gated out, a verbatim
 * copy of the previous frame. */
#define ESC124_FLAGS 0x00880000u
#define HEMPTY ((uint64_t)-1)
/* Longest run the skip VLC can encode (1 + 3 + 7 + 12 bits: 135 + 4095). */
#define ESC124_MAX_SKIP 4230u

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

/* Emit a skip-run count as the decoder's escalating VLC (1, then +3, +7, +12 bits
 * at the thresholds) -- the inverse of decode_skip_count. v must be <= 4230. */
static void put_skip(PutBits *pb, unsigned v)
{
    if (v == 0) { pb_put1(pb, 0); return; }
    pb_put1(pb, 1);
    if (v <= 7) { pb_put(pb, v - 1, 3); return; }
    pb_put(pb, 7, 3);                            /* escape into the +7 field */
    if (v <= 134) { pb_put(pb, v - 8, 7); return; }
    pb_put(pb, 127, 7);                          /* escape into the +12 field */
    pb_put(pb, v - 135, 12);
}

static void store_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int ilog2(unsigned x) { int n = -1; while (x) { n++; x >>= 1; } return n; }

/* Fit a 2x2 macroblock (pixels TL,TR,BL,BR as RGB555) to the codec's model: a
 * 4-bit mask assigning each pixel to colour c0 or c1. For every partition the best
 * colour is the group's per-channel mean rounded to 5 bits (squared error is
 * separable), so we try all 16 masks and keep the least-error one. A <=2-colour
 * macroblock is reproduced exactly (the matching partition has zero error). */
static MBEnt fit_mb(const uint16_t px[4])
{
    int pr[4], pg[4], pb_[4], j;
    unsigned m, best_mask = 0;
    long best_err = LONG_MAX;
    uint16_t best0 = 0, best1 = 0;
    MBEnt out;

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
    out.mask = (uint8_t)best_mask; out.c0 = best0; out.c1 = best1;
    return out;
}

/* Canonicalise a macroblock so equal reconstructions share one dedup key: a
 * one-colour block becomes mask 0 with c1 = c0; otherwise order the two colours
 * (swapping inverts the mask -- same pixels). */
static void canon(MBEnt *m)
{
    if (m->mask == 0) { m->c1 = m->c0; }
    else if (m->mask == 0xf) { m->c0 = m->c1; m->mask = 0; }
    else if (m->c0 > m->c1) {
        uint16_t t = m->c0; m->c0 = m->c1; m->c1 = t;
        m->mask = (uint8_t)(~m->mask & 0xf);
    }
}

static uint64_t mb_key(const MBEnt *m)
{
    return ((uint64_t)m->mask << 30) | ((uint64_t)(m->c0 & 0x7fffu) << 15)
         | (uint64_t)(m->c1 & 0x7fffu);
}

/* The four RGB555 pixels of macroblock slot k in superblock sb (TL,TR,BL,BR). */
static void gather_mb(const ReplayEsc124Enc *e, const uint16_t *px,
                      unsigned sb, unsigned k, uint16_t out[4])
{
    unsigned sx = (sb % (unsigned)e->sb_w) * 8u;
    unsigned sy = (sb / (unsigned)e->sb_w) * 8u;
    unsigned x = sx + 2u * (k & 3u);
    unsigned y = sy + 2u * (k >> 2);
    size_t row = (size_t)y * (size_t)e->width + (size_t)x;
    out[0] = px[row];                          /* TL */
    out[1] = px[row + 1];                       /* TR */
    out[2] = px[row + (size_t)e->width];        /* BL */
    out[3] = px[row + (size_t)e->width + 1];    /* BR */
}

/* Reconstruct the RGB555 (bit 15 set, as the decoder writes) of macroblock slot k
 * of a fitted superblock into the width-strided recon frame at superblock sb. */
static void recon_mb(const ReplayEsc124Enc *e, unsigned sb, unsigned k, MBEnt m)
{
    unsigned sx = (sb % (unsigned)e->sb_w) * 8u;
    unsigned sy = (sb / (unsigned)e->sb_w) * 8u;
    unsigned x = sx + 2u * (k & 3u);
    unsigned y = sy + 2u * (k >> 2);
    size_t r0 = (size_t)y * (size_t)e->width + (size_t)x;
    size_t r1 = r0 + (size_t)e->width;
    e->recon[r0]     = (uint16_t)(((m.mask >> 0) & 1u ? m.c1 : m.c0) | 0x8000u);
    e->recon[r0 + 1] = (uint16_t)(((m.mask >> 1) & 1u ? m.c1 : m.c0) | 0x8000u);
    e->recon[r1]     = (uint16_t)(((m.mask >> 2) & 1u ? m.c1 : m.c0) | 0x8000u);
    e->recon[r1 + 1] = (uint16_t)(((m.mask >> 3) & 1u ? m.c1 : m.c0) | 0x8000u);
}

/* True if fitted superblock sb reconstructs to something different from what the
 * recon frame already holds (i.e. it must be coded rather than skipped). */
static int sb_changed(const ReplayEsc124Enc *e, unsigned sb, const MBEnt *mb16)
{
    unsigned sx = (sb % (unsigned)e->sb_w) * 8u;
    unsigned sy = (sb / (unsigned)e->sb_w) * 8u;
    unsigned k;
    for (k = 0; k < 16; k++) {
        MBEnt m = mb16[k];
        unsigned x = sx + 2u * (k & 3u), y = sy + 2u * (k >> 2);
        size_t r0 = (size_t)y * (size_t)e->width + (size_t)x;
        size_t r1 = r0 + (size_t)e->width;
        uint16_t p0 = (uint16_t)(((m.mask >> 0) & 1u ? m.c1 : m.c0) | 0x8000u);
        uint16_t p1 = (uint16_t)(((m.mask >> 1) & 1u ? m.c1 : m.c0) | 0x8000u);
        uint16_t p2 = (uint16_t)(((m.mask >> 2) & 1u ? m.c1 : m.c0) | 0x8000u);
        uint16_t p3 = (uint16_t)(((m.mask >> 3) & 1u ? m.c1 : m.c0) | 0x8000u);
        if (e->recon[r0] != p0 || e->recon[r0 + 1] != p1
         || e->recon[r1] != p2 || e->recon[r1 + 1] != p3)
            return 1;
    }
    return 0;
}

/* ---- public API ----------------------------------------------------------- */
ReplayEsc124Enc *replay_esc124enc_open(unsigned width, unsigned height)
{
    ReplayEsc124Enc *e;
    size_t nmb, npx;
    if (width == 0 || height == 0 || (width % 8) || (height % 8))
        return NULL;
    e = calloc(1, sizeof *e);
    if (e == NULL)
        return NULL;
    e->width = (int)width; e->height = (int)height;
    e->sb_w = (int)(width / 8); e->sb_h = (int)(height / 8);
    e->num_sb = (unsigned)e->sb_w * (unsigned)e->sb_h;
    npx = (size_t)width * (size_t)height;
    nmb = (size_t)e->num_sb * 16u;
    e->hcap = 16;
    while (e->hcap < nmb * 2u) e->hcap <<= 1;

    e->recon = calloc(npx, sizeof(uint16_t));
    e->fits  = malloc(nmb * sizeof(MBEnt));
    e->mbidx = malloc(nmb * sizeof(uint32_t));
    e->coded = malloc(e->num_sb);
    e->cbook = malloc(nmb * sizeof(MBEnt));
    e->hkey  = malloc(e->hcap * sizeof(uint64_t));
    e->hval  = malloc(e->hcap * sizeof(uint32_t));
    if (!e->recon || !e->fits || !e->mbidx || !e->coded || !e->cbook
        || !e->hkey || !e->hval) {
        replay_esc124enc_close(e);
        return NULL;
    }
    return e;
}

void replay_esc124enc_close(ReplayEsc124Enc *e)
{
    if (e == NULL)
        return;
    free(e->recon); free(e->fits); free(e->mbidx); free(e->coded);
    free(e->cbook); free(e->hkey); free(e->hval);
    free(e);
}

size_t replay_esc124enc_frame_rgb555(ReplayEsc124Enc *e, const uint16_t *px,
                                     uint8_t *out, size_t cap)
{
    PutBits pb;
    unsigned sb, k, cbook_n, since, depth;
    unsigned coded_count = 0;
    int first_mb, last_coded;
    size_t total, i;

    if (e == NULL || px == NULL || out == NULL || cap < 8)
        return 0;

    /* Pass 1: fit every superblock, and decide skip vs code by comparing its
     * reconstruction against what the decoder still holds (recon). Cap skip runs at
     * the VLC's reach by force-coding once a run would overflow it. */
    since = 0;
    for (sb = 0; sb < e->num_sb; sb++) {
        MBEnt *mb16 = &e->fits[(size_t)sb * 16u];
        int changed;
        for (k = 0; k < 16; k++) {
            uint16_t q[4];
            gather_mb(e, px, sb, k, q);
            mb16[k] = fit_mb(q);
            canon(&mb16[k]);
        }
        changed = e->have_prev ? sb_changed(e, sb, mb16) : 1;
        if (!changed && since >= ESC124_MAX_SKIP) changed = 1;
        e->coded[sb] = (uint8_t)changed;
        if (changed) {
            for (k = 0; k < 16; k++) recon_mb(e, sb, k, mb16[k]);
            since = 0; coded_count++;
        } else {
            since++;
        }
    }

    /* Nothing changed: emit a gated-out header -- the decoder copies the previous
     * frame verbatim. */
    if (coded_count == 0) {
        memset(out, 0, 8);
        store_le32(out + 4, 8);
        e->have_prev = 1;
        return 8;
    }

    /* Pass 2: build the deduplicated global codebook from the coded superblocks. */
    memset(e->hkey, 0xFF, e->hcap * sizeof(uint64_t));
    cbook_n = 0;
    for (sb = 0; sb < e->num_sb; sb++) {
        if (!e->coded[sb]) continue;
        for (k = 0; k < 16; k++) {
            MBEnt m = e->fits[(size_t)sb * 16u + k];
            uint64_t key = mb_key(&m);
            size_t h = (size_t)((key * 2654435761u) & (uint64_t)(e->hcap - 1));
            for (;;) {
                if (e->hkey[h] == HEMPTY) {
                    e->hkey[h] = key; e->hval[h] = cbook_n;
                    e->cbook[cbook_n] = m;
                    e->mbidx[(size_t)sb * 16u + k] = cbook_n;
                    cbook_n++;
                    break;
                }
                if (e->hkey[h] == key) {
                    e->mbidx[(size_t)sb * 16u + k] = e->hval[h];
                    break;
                }
                h = (h + 1) & (e->hcap - 1);
            }
        }
    }
    depth = (unsigned)ilog2(cbook_n - 1) + 1;   /* == the decoder's derivation */

    /* Pass 3: emit. */
    memset(out, 0, cap);                        /* pb_put only sets 1-bits */
    pb.buf = out; pb.cap = cap; pb.bitpos = 64; pb.ovf = 0;   /* after 8-byte header */

    /* Codebook resend (decoder slot 2): 20-bit entry count, then 34 bits each. */
    pb_put(&pb, cbook_n, 20);
    for (i = 0; i < cbook_n; i++) {
        pb_put(&pb, e->cbook[i].mask, 4);
        pb_put(&pb, e->cbook[i].c0 & 0x7fffu, 15);
        pb_put(&pb, e->cbook[i].c1 & 0x7fffu, 15);
    }

    /* Placement: skip runs between coded superblocks; each coded one via the sub==0
     * pattern path (selector 0xf -> mask 0xffff for free), 16 macroblocks in slot
     * order. The first macroblock of the frame switches codebook 0->2. */
    first_mb = 1; last_coded = -1;
    for (sb = 0; sb < e->num_sb; sb++) {
        if (!e->coded[sb]) continue;
        put_skip(&pb, sb - (unsigned)(last_coded + 1));
        pb_put1(&pb, 1);                        /* leading bit -> pattern path */
        pb_put1(&pb, 0);                        /* sub = 0 (compact-mask mode) */
        pb_put(&pb, 0xf, 4);                    /* selector 0xf -> default 0xffff */
        for (k = 0; k < 16; k++) {
            if (first_mb) { pb_put1(&pb, 1); pb_put1(&pb, 1); first_mb = 0; }
            else            pb_put1(&pb, 0);    /* no codebook switch (stay on 2) */
            pb_put(&pb, e->mbidx[(size_t)sb * 16u + k], depth);
        }
        last_coded = (int)sb;
    }
    /* Trailing skips need an explicit run so the decoder does not read past the
     * data; a run to the last coded superblock leaves none. */
    if (last_coded < (int)e->num_sb - 1)
        put_skip(&pb, e->num_sb - 1u - (unsigned)last_coded);

    if (pb.ovf)
        return 0;
    total = 8 + (pb.bitpos - 64 + 7) / 8;
    if (total > cap)
        return 0;
    store_le32(out, ESC124_FLAGS);
    store_le32(out + 4, (uint32_t)total);
    e->have_prev = 1;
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
