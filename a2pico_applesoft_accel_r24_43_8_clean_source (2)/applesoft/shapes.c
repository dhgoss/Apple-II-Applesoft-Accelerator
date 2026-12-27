#include "applesoft/shapes.h"

/* Applesoft ROM $F5BA: COS(90*x/16)*256 - 1, x=0..16. */
static const uint8_t cos_table[17] = {
    0xFF,0xFE,0xFA,0xF4,0xEC,0xE1,0xD4,0xC5,0xB4,
    0xA1,0x8D,0x78,0x61,0x49,0x31,0x18,0xFF
};

static void move_one(int dir, int *x, int *y) {
    switch (dir & 3) {
        case 0: if (--*y < 0) *y = 191; break;       /* up */
        case 1: if (++*x >= 280) *x = 0; break;      /* right */
        case 2: if (++*y >= 192) *y = 0; break;      /* down */
        default: if (--*x < 0) *x = 279; break;      /* left */
    }
}

static void render_component(uint8_t vector, uint8_t quadrant, uint8_t extra_quarter,
                             bool xdraw, int *x, int *y,
                             AsShapePlotFn plot, void *ctx) {
    if ((vector & 0x04u) && plot) plot(*x, *y, xdraw, ctx);
    move_one((int)((vector + quadrant + extra_quarter) & 3u), x, y);
}

bool as_shape_render(const uint8_t *shape, size_t shape_len,
                     uint8_t scale, uint8_t rotation, bool xdraw,
                     int *x, int *y, AsShapePlotFn plot, void *ctx) {
    if (!shape || !x || !y) return false;

    const uint8_t r = (uint8_t)(rotation & 0x0Fu);
    const uint8_t quadrant = (uint8_t)((rotation >> 4) & 3u);
    const uint8_t dx = cos_table[r];
    const uint8_t dy = (uint8_t)(cos_table[16u-r] + 1u);
    const uint16_t reps = scale ? scale : 256u;

    for (size_t pos = 0; pos < shape_len; ++pos) {
        uint8_t packed = shape[pos];
        if (!packed) return true;

        while (packed) {
            const uint8_t vector = packed;
            uint8_t ex = 0x80u, ey = 0x80u;

            for (uint16_t i = 0; i < reps; ++i) {
                /* ROM uses SEC / ADC dx, hence the +1 here. */
                uint16_t sx = (uint16_t)ex + (uint16_t)dx + 1u;
                ex = (uint8_t)sx;
                if (sx > 0xFFu)
                    render_component(vector, quadrant, 0, xdraw, x, y, plot, ctx);

                /* ROM clears carry before the sine accumulator. */
                uint16_t sy = (uint16_t)ey + (uint16_t)dy;
                ey = (uint8_t)sy;
                if (sy > 0xFFu)
                    render_component(vector, quadrant, 1, xdraw, x, y, plot, ctx);
            }
            packed >>= 3;
        }
    }
    return false;
}
