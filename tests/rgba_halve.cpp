// Halving an RGBA8 image in place (port/rgba_halve.h), used by the MiniGL
// backend for textures larger than the card takes (Voodoo 3: 256).
#include "port/rgba_halve.h"

#include <cstdio>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main()
{
    // 4x2 -> 2x1: each output is the rounded mean of its 2x2 block, per channel.
    unsigned char img[4 * 2 * 4];
    for (int i = 0; i < 4 * 2; ++i)
        for (int c = 0; c < 4; ++c)
            img[i * 4 + c] = (unsigned char)(i * 10 + c);
    int w = 4, h = 2;
    RgbaHalve(img, &w, &h);
    REQUIRE(w == 2 && h == 1);
    // Block 0: texels 0, 1, 4, 5 -> (0 + 10 + 40 + 50) / 4 = 25.
    REQUIRE(img[0] == 25 && img[1] == 26 && img[3] == 28);
    // Block 1: texels 2, 3, 6, 7 -> (20 + 30 + 60 + 70) / 4 = 45.
    REQUIRE(img[4] == 45 && img[7] == 48);

    // Rounding and full range: 255, 255, 255, 254 -> 255 (1019 + 2) / 4.
    unsigned char sat[2 * 2 * 4] = { 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 254, 0, 0, 0 };
    w = 2; h = 2;
    RgbaHalve(sat, &w, &h);
    REQUIRE(w == 1 && h == 1 && sat[0] == 255);

    // A one-texel-high strip halves only its width.
    unsigned char strip[4 * 4] = { 0, 0, 0, 0, 100, 0, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0 };
    w = 4; h = 1;
    RgbaHalve(strip, &w, &h);
    REQUIRE(w == 2 && h == 1 && strip[0] == 50 && strip[4] == 8);

    // A one-texel-wide column halves only its height.
    unsigned char column[4 * 4] = { 0, 0, 0, 0, 100, 0, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0 };
    w = 1; h = 4;
    RgbaHalve(column, &w, &h);
    REQUIRE(w == 1 && h == 2 && column[0] == 50 && column[4] == 8);

    // 1024x1024 down to 256x256 in place: a uniform image stays uniform.
    static unsigned char big[1024 * 1024 * 4];
    for (unsigned i = 0; i < sizeof(big); ++i)
        big[i] = (unsigned char)(i % 4 * 60 + 3);
    w = 1024; h = 1024;
    while (w > 256 || h > 256)
        RgbaHalve(big, &w, &h);
    REQUIRE(w == 256 && h == 256);
    for (int i = 0; i < 256 * 256 * 4; ++i)
        REQUIRE(big[i] == i % 4 * 60 + 3);
    return 0;
}
