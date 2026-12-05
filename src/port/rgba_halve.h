/*
 * Halving an RGBA8 image in place, for renderers whose card takes smaller
 * textures than the game loads (MiniGL on a Voodoo 3: 256x256 at most,
 * while the car and stage use 512 and 1024).
 *
 * Each output texel is the rounded mean of a 2x2 block; a side of 1 stays 1
 * and averages a 2x1 or 1x2 block. Output texel k is written at byte 4k,
 * while every texel still to be read lies at 4k + 4 or above, so the image
 * can be halved where it is. Odd sides drop their last column or row.
 */
#ifndef OPENCMR2_PORT_RGBA_HALVE_H
#define OPENCMR2_PORT_RGBA_HALVE_H

static inline void RgbaHalve(unsigned char *rgba, int *width, int *height)
{
    const int w = *width, h = *height;
    const int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
    const int dx = w > 1 ? 4 : 0;                  /* bytes to the right neighbour */
    const long dy = h > 1 ? (long)w * 4 : 0;       /* bytes to the neighbour below */
    unsigned char *out = rgba;
    for (int y = 0; y < nh; ++y) {
        for (int x = 0; x < nw; ++x) {
            const unsigned char *p = rgba + ((long)(h > 1 ? 2 * y : y) * w + (w > 1 ? 2 * x : x)) * 4;
            for (int c = 0; c < 4; ++c)
                out[c] = (unsigned char)((p[c] + p[c + dx] + p[c + dy] + p[c + dy + dx] + 2) / 4);
            out += 4;
        }
    }
    *width = nw;
    *height = nh;
}

#endif
