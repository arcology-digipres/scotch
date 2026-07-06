#ifndef REPLAY_ESCAPE124_ENC_H
#define REPLAY_ESCAPE124_ENC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Encoder for Eidos/Acorn "Escape" video format 124 (RGB555 block codec). Produces
 * frames the in-tree decoder (replay_escape124.c) reproduces exactly;
 * format-compatible, not bit-compatible with the Eidos encoder.
 *
 * 124's fundamental unit is a 2x2 macroblock stored as a 4-bit mask selecting
 * between two RGB555 colours -- so a macroblock carries at most *two* distinct
 * colours (see docs/spec/eidos-escape.md § Type 124). Every macroblock of a real
 * 124 frame therefore has <=2 colours, and this encoder reproduces such frames
 * losslessly; an arbitrary RGB source is quantised to the best two colours per
 * macroblock (least-squares), so >2-colour regions are approximated.
 *
 * The encoder is stateful: it tracks the exact reconstruction the decoder holds and
 * emits successive frames as deltas, run-length skipping superblocks that are
 * unchanged (skips never alter the output, only shrink it). Each frame references a
 * deduplicated global codebook of just the macroblocks it uses. Output is an 8-byte
 * escape124 frame header (`u32le flags`, `u32le size`) followed by the LSB-first
 * block bitstream; concatenate frames into ARMovie video chunks as the container
 * requires. Placement takes a quirk-free pattern path, avoiding the decoder's
 * main-loop dword look-ahead quirk entirely. Call the frame functions in display
 * order; the first frame is a full intra frame.
 */
typedef struct ReplayEsc124Enc ReplayEsc124Enc;

/* Open an encoder for a width x height frame (both multiples of 8). NULL on bad
 * dimensions or allocation failure. */
ReplayEsc124Enc *replay_esc124enc_open(unsigned width, unsigned height);
void replay_esc124enc_close(ReplayEsc124Enc *e);

/* Encode one frame from native RGB555 (`0RRRRRGGGGGBBBBB`, one uint16 per pixel,
 * width*height in raster order; bit 15 is ignored). Reproduces <=2-colour
 * macroblocks exactly. Returns the frame length in bytes, or 0 on error/overflow. */
size_t replay_esc124enc_frame_rgb555(ReplayEsc124Enc *e, const uint16_t *px,
                                     uint8_t *out, size_t cap);

/* Encode one frame from RGB888 (width*height*3, the opened dimensions), reduced to
 * RGB555. Returns the frame length in bytes, or 0 on error/overflow. */
size_t replay_esc124enc_frame_rgb(ReplayEsc124Enc *e, const uint8_t *rgb,
                                  uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* REPLAY_ESCAPE124_ENC_H */
