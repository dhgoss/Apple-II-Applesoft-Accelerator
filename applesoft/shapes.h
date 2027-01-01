#ifndef ACCEL_APPLESOFT_SHAPES_H
#define ACCEL_APPLESOFT_SHAPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*AsShapePlotFn)(int x, int y, bool xdraw, void *ctx);

/*
 * Render one zero-terminated Applesoft shape definition.
 *
 * This follows the ROM DRAW/XDRAW DDA closely:
 *  - shape vector groups are processed A,B,C (low 3 bits first)
 *  - SCALE=0 means 256 iterations per vector
 *  - ROT repeats every 64 values; low nibble uses the ROM cosine table
 *  - movement wraps at all four HGR edges like the Apple II ROM
 *
 * x/y are both input start position and output final shape cursor position.
 * Returns false if no terminator appears within shape_len bytes.
 */
bool as_shape_render(const uint8_t *shape, size_t shape_len,
                     uint8_t scale, uint8_t rotation, bool xdraw,
                     int *x, int *y, AsShapePlotFn plot, void *ctx);

#endif
