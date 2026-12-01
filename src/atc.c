/* AMD ATC texture decoding. This copy of the game ships Adreno-only ATC textures,
 * which Mali GPUs cannot sample, so we decode them when they are uploaded. */
#include "port.h"
#include <stdlib.h>
#include <string.h>

#define GL_ATC_RGB_AMD 0x8C92
#define GL_ATC_RGBA_EXPLICIT_ALPHA_AMD 0x8C93
#define GL_ATC_RGBA_INTERPOLATED_ALPHA_AMD 0x87EE

int atc_is_atc(unsigned fmt) {
    return fmt == GL_ATC_RGB_AMD || fmt == GL_ATC_RGBA_EXPLICIT_ALPHA_AMD || fmt == GL_ATC_RGBA_INTERPOLATED_ALPHA_AMD;
}
int atc_has_alpha(unsigned fmt) { return fmt != GL_ATC_RGB_AMD; }

static void decode_color(const uint8_t *b, uint8_t out[16][4]) {
    uint16_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
    uint32_t idx = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
    int r0 = (c0 >> 10) & 31, g0 = (c0 >> 5) & 31, b0 = c0 & 31;
    int r1 = (c1 >> 11) & 31, g1 = (c1 >> 5) & 63, b1 = c1 & 31;
    int c[4][3];
    c[0][0] = (r0 << 3) | (r0 >> 2); c[0][1] = (g0 << 3) | (g0 >> 2); c[0][2] = (b0 << 3) | (b0 >> 2);
    c[3][0] = (r1 << 3) | (r1 >> 2); c[3][1] = (g1 << 2) | (g1 >> 4); c[3][2] = (b1 << 3) | (b1 >> 2);
    if (c0 & 0x8000) {
        /* alternative mode: black, c0 - c1/4, c0, c1 */
        for (int k = 0; k < 3; k++) {
            int v = c[0][k] - c[3][k] / 4;
            c[1][k] = v < 0 ? 0 : v;
            c[2][k] = c[0][k];
            c[0][k] = 0;
        }
    } else {
        for (int k = 0; k < 3; k++) {
            c[1][k] = (5 * c[0][k] + 3 * c[3][k]) / 8;
            c[2][k] = (3 * c[0][k] + 5 * c[3][k]) / 8;
        }
    }
    for (int i = 0; i < 16; i++) {
        int s = (idx >> (2 * i)) & 3;
        out[i][0] = c[s][0]; out[i][1] = c[s][1]; out[i][2] = c[s][2]; out[i][3] = 255;
    }
}

static void decode_alpha_explicit(const uint8_t *b, uint8_t out[16][4]) {
    for (int i = 0; i < 16; i++) {
        int a = (b[i / 2] >> ((i & 1) * 4)) & 15;
        out[i][3] = a * 17;
    }
}

static void decode_alpha_interp(const uint8_t *b, uint8_t out[16][4]) {
    int a0 = b[0], a1 = b[1];
    int a[8];
    a[0] = a0; a[1] = a1;
    if (a0 > a1) for (int i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a0 + i * a1) / 7;
    else {
        for (int i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a0 + i * a1) / 5;
        a[6] = 0; a[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i][3] = a[(bits >> (3 * i)) & 7];
}

/* Decode to tightly packed RGBA8 (w*h*4). */
void atc_decode(unsigned fmt, int w, int h, const uint8_t *src, uint8_t *dst) {
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    int bsize = fmt == GL_ATC_RGB_AMD ? 8 : 16;
    uint8_t px[16][4];
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            const uint8_t *b = src + (by * bw + bx) * bsize;
            if (fmt == GL_ATC_RGB_AMD) decode_color(b, px);
            else {
                decode_color(b + 8, px);
                if (fmt == GL_ATC_RGBA_EXPLICIT_ALPHA_AMD) decode_alpha_explicit(b, px);
                else decode_alpha_interp(b, px);
            }
            for (int y = 0; y < 4; y++) {
                int yy = by * 4 + y;
                if (yy >= h) break;
                for (int x = 0; x < 4; x++) {
                    int xx = bx * 4 + x;
                    if (xx >= w) break;
                    memcpy(dst + (yy * w + xx) * 4, px[y * 4 + x], 4);
                }
            }
        }
}

/* RGBA8 -> 16-bit in place-safe conversions (dst may equal src) */
void rgba_to_565(const uint8_t *s, uint16_t *d, int n) {
    for (int i = 0; i < n; i++, s += 4) d[i] = (uint16_t)((s[0] >> 3) << 11 | (s[1] >> 2) << 5 | (s[2] >> 3));
}
void rgba_to_4444(const uint8_t *s, uint16_t *d, int n) {
    for (int i = 0; i < n; i++, s += 4) d[i] = (uint16_t)((s[0] >> 4) << 12 | (s[1] >> 4) << 8 | (s[2] >> 4) << 4 | (s[3] >> 4));
}
