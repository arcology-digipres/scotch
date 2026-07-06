/* Encoder round-trip test for Escape 124. A 124 macroblock (2x2) is a 4-bit mask
 * over two RGB555 colours, so it holds at most two distinct colours. Core checks:
 *  1. any frame whose every macroblock has <=2 colours re-encodes losslessly;
 *  2. an arbitrary (many-colour) frame still decodes, and every decoded macroblock
 *     honours the <=2-colours-per-2x2 invariant.
 * Self-contained -- no external fixtures. */

#include "replay/replay_escape124.h"
#include "replay/replay_escape124_enc.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 32
#define H 24                 /* multiples of 8; 4x3 = 12 superblocks */

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL: %s\n", (msg)); failures++; } \
} while (0)
#define PX(xx, yy) ((size_t)(yy) * (size_t)W + (size_t)(xx))

static uint16_t src[W * H];
static uint8_t  out[1 << 16];

/* Number of distinct 15-bit colours in the 2x2 macroblock at (x0,y0). */
static int mb_colours(const uint16_t *px, int x0, int y0)
{
    uint16_t c[4];
    int n = 0, i, j;
    c[0] = px[PX(x0, y0)]       & 0x7fffu;
    c[1] = px[PX(x0 + 1, y0)]   & 0x7fffu;
    c[2] = px[PX(x0, y0 + 1)]   & 0x7fffu;
    c[3] = px[PX(x0 + 1, y0 + 1)] & 0x7fffu;
    for (i = 0; i < 4; i++) {
        int seen = 0;
        for (j = 0; j < i; j++) if (c[j] == c[i]) seen = 1;
        if (!seen) n++;
    }
    return n;
}

int main(void)
{
    ReplayEsc124Enc *enc = replay_esc124enc_open(W, H);
    ReplayEsc124 *dec = replay_esc124_open(W, H);
    const uint16_t *fr;
    size_t len;
    unsigned seed = 0x1234u;
    int mx, my, x, y, ok;

    if (enc == NULL || dec == NULL) { fprintf(stderr, "open failed\n"); return 1; }

    /* (1) A frame built two-colours-per-macroblock: pick colours A,B and a 4-bit
     * pattern for each 2x2. This is exactly the codec's model, so it must survive
     * encode -> decode unchanged (ignoring the decoder's bit-15 alpha). */
    for (my = 0; my < H / 2; my++)
        for (mx = 0; mx < W / 2; mx++) {
            uint16_t a, b;
            unsigned pat, j;
            seed = seed * 1103515245u + 12345u; a = (uint16_t)((seed >> 9) & 0x7fffu);
            seed = seed * 1103515245u + 12345u; b = (uint16_t)((seed >> 9) & 0x7fffu);
            seed = seed * 1103515245u + 12345u; pat = (seed >> 13) & 0xfu;
            for (j = 0; j < 4; j++) {
                x = mx * 2 + (int)(j & 1u); y = my * 2 + (int)(j >> 1);
                src[PX(x, y)] = ((pat >> j) & 1u) ? b : a;
            }
        }
    len = replay_esc124enc_frame_rgb555(enc, src, out, sizeof out);
    CHECK(len > 0, "two-colour frame encoded");
    CHECK(replay_esc124_decode(dec, out, len) == 0, "two-colour frame decodes");
    fr = replay_esc124_frame(dec);
    ok = 1;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            if ((fr[PX(x, y)] & 0x7fffu) != (src[PX(x, y)] & 0x7fffu))
                ok = 0;
    CHECK(ok, "two-colour frame reproduced losslessly");

    /* (2) An arbitrary many-colour frame (a diagonal RGB gradient). It cannot be
     * exact, but it must decode and every decoded 2x2 must have <=2 colours. */
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            unsigned r = (unsigned)(x * 31 / (W - 1));
            unsigned g = (unsigned)(y * 31 / (H - 1));
            unsigned bl = (unsigned)((x + y) * 31 / (W + H - 2));
            src[PX(x, y)] = (uint16_t)((r << 10) | (g << 5) | bl);
        }
    len = replay_esc124enc_frame_rgb555(enc, src, out, sizeof out);
    CHECK(len > 0, "gradient frame encoded");
    CHECK(replay_esc124_decode(dec, out, len) == 0, "gradient frame decodes");
    fr = replay_esc124_frame(dec);
    ok = 1;
    for (y = 0; y < H; y += 2)
        for (x = 0; x < W; x += 2)
            if (mb_colours(fr, x, y) > 2) ok = 0;
    CHECK(ok, "every decoded macroblock has <=2 colours");

    /* (3) Idempotency on codec-shaped content: the decoded gradient (every 2x2 now
     * <=2 colours, like any real 124 frame) must re-encode losslessly -- the same
     * property that makes re-encoding a real ESCAPE.RPL frame byte-exact. */
    {
        static uint16_t d1[W * H];
        memcpy(d1, fr, sizeof d1);
        len = replay_esc124enc_frame_rgb555(enc, d1, out, sizeof out);
        CHECK(len > 0, "decoded frame re-encoded");
        CHECK(replay_esc124_decode(dec, out, len) == 0, "re-decode ok");
        fr = replay_esc124_frame(dec);
        ok = 1;
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                if ((fr[PX(x, y)] & 0x7fffu) != (d1[PX(x, y)] & 0x7fffu)) ok = 0;
        CHECK(ok, "decoded 124 content re-encodes losslessly (idempotent)");
    }

    replay_esc124_close(dec);
    replay_esc124enc_close(enc);

    /* (4) Inter-frame skips: a frame that changes only one superblock re-encodes to
     * far fewer bytes than the first, and still decodes exactly. */
    {
        ReplayEsc124Enc *e2 = replay_esc124enc_open(W, H);
        ReplayEsc124 *d2 = replay_esc124_open(W, H);
        static uint16_t a[W * H];
        size_t la, lb;
        if (e2 == NULL || d2 == NULL) { fprintf(stderr, "open2 failed\n"); return 1; }
        for (my = 0; my < H / 2; my++)
            for (mx = 0; mx < W / 2; mx++) {
                uint16_t col = (uint16_t)(((mx + my) & 1) ? 0x7fff : 0x0421);
                for (x = 0; x < 2; x++)
                    for (y = 0; y < 2; y++)
                        a[PX(mx * 2 + x, my * 2 + y)] = col;
            }
        la = replay_esc124enc_frame_rgb555(e2, a, out, sizeof out);
        CHECK(la > 0 && replay_esc124_decode(d2, out, la) == 0, "frame A encodes/decodes");

        a[PX(0, 0)] = a[PX(1, 0)] = a[PX(0, 1)] = a[PX(1, 1)] = 0x1234; /* one macroblock */
        lb = replay_esc124enc_frame_rgb555(e2, a, out, sizeof out);
        CHECK(lb > 0 && replay_esc124_decode(d2, out, lb) == 0, "frame B encodes/decodes");
        CHECK(lb * 2 < la, "one-superblock change is much smaller than the intra frame");
        fr = replay_esc124_frame(d2);
        ok = 1;
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                if ((fr[PX(x, y)] & 0x7fffu) != (a[PX(x, y)] & 0x7fffu)) ok = 0;
        CHECK(ok, "delta frame decodes to the updated image");

        /* An unchanged frame codes to the 8-byte gated header. */
        lb = replay_esc124enc_frame_rgb555(e2, a, out, sizeof out);
        CHECK(lb == 8, "unchanged frame is an 8-byte copy");
        CHECK(replay_esc124_decode(d2, out, lb) == 0, "copy frame decodes");
        replay_esc124_close(d2);
        replay_esc124enc_close(e2);
    }

    if (failures == 0) printf("OK\n");
    return failures != 0;
}
