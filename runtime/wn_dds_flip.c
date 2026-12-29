/* nv_dds::CDDSImage::flip (0x10ef220) for block-compressed levels that are not whole blocks (1014x1014, 750x750).
 * The game turns every texture upside down after loading it, a row of blocks at a time, and counts the blocks as
 * width / 4 and height / 4, rounded down. A 1014 wide level has 254 blocks in a row, not 253: every "row" it swapped
 * began one block further off, the picture came out sheared, and the texels past the picture's edge (transparent
 * black in most DXT1 files) ran through it as slanted lines. Deus Vult's desert.dds (2028x2028, 1014 at half detail)
 * had them all over the sand and the world map: the dotted lines. The original Linux game has the same bug.
 * Here: whole rows of blocks, rounded up, and the texels past the picture get the nearest texel of the picture (the
 * deko3d layer shows them: its image is rounded up to whole blocks). Levels of whole blocks go to the game's own code.
 * Needs 10ef220 in build/split.txt (its callers are in the same generated file). */
#include <stdint.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"

/* 16 fields of `bits` bits, row by row: field (x, y) from (min(x, cw - 1), my[y]) */
static uint64_t remap(uint64_t v, int bits, int cw, const int my[4]) {
    uint64_t m = (1ull << bits) - 1, o = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            o |= ((v >> ((my[y] * 4 + (x < cw ? x : cw - 1)) * bits)) & m) << ((y * 4 + x) * bits);
    return o;
}

/* the level upside down, in place; bs: 8 (DXT1) or 16 (DXT3; dxt5: DXT5) */
void wn_dds_flip_level(uint8_t *d, uint32_t w, uint32_t h, uint32_t bs, int dxt5) {
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (uint32_t t = 0, b = bh - 1; t < b; t++, b--)
        wn_native_dds_swap((uint64_t)(uintptr_t)(d + (size_t)t * bw * bs), (uint64_t)(uintptr_t)(d + (size_t)b * bw * bs), bw * bs);
    int ch = h % 4 ? (int)(h % 4) : 4;
    for (uint32_t by = 0; by < bh; by++) {
        int my[4];
        for (int y = 0; y < 4; y++)
            my[y] = h < 4 ? (y < (int)h ? (int)h - 1 - y : 0)       /* one row of blocks: the picture stays at its top */
                  : by == 0 && 3 - y >= ch ? ch - 1 : 3 - y;        /* the picture's last rows, now the first */
        for (uint32_t bx = 0; bx < bw; bx++) {
            int cw = bx == bw - 1 && w % 4 ? (int)(w % 4) : 4;
            uint8_t *b = d + ((size_t)by * bw + bx) * bs;
            if (bs == 16) {
                uint64_t a = 0;
                if (dxt5) { memcpy(&a, b + 2, 6); a = remap(a, 3, cw, my); memcpy(b + 2, &a, 6); }
                else { memcpy(&a, b, 8); a = remap(a, 4, cw, my); memcpy(b, &a, 8); }
                b += 8;
            }
            uint32_t i;
            memcpy(&i, b + 4, 4);
            i = (uint32_t)remap(i, 2, cw, my);
            memcpy(b + 4, &i, 4);
        }
    }
}

#ifndef WN_DDS_FLIP_TEST
/* CDDSImage: +0 the GL format. CSurface: +8 width, +0xc height, +0x10 depth, +0x14 bytes, +0x18 the data */
void __real_f_10ef220(uint64_t rdi, uint64_t rsi, uint64_t rsp);
void __wrap_f_10ef220(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    uint32_t fmt = LD32(rdi), w = LD32(rsi + 8), h = LD32(rsi + 0xc), bs = fmt == 0x83f1 ? 8 : 16;
    uint64_t data = LD64(rsi + 0x18);
    if (fmt < 0x83f1 || fmt > 0x83f3 || !data || !((w > 4 && w % 4) || (h > 4 && h % 4)) ||
        (uint64_t)((w + 3) / 4) * ((h + 3) / 4) * bs > LD32(rsi + 0x14)) {
        __real_f_10ef220(rdi, rsi, rsp);
        return;
    }
    wn_dds_flip_level((uint8_t *)(uintptr_t)data, w, h, bs, fmt == 0x83f3);
}
#endif
