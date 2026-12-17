/* synthetic textured frames shared by the match test and the benchmark */
#ifndef SYNTH_H
#define SYNTH_H
#include <math.h>
#include <stdint.h>

static inline double hash01(int x, int y, int s)
{
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
}

/* smooth multi-octave value noise in [0,255], defined for any real coordinate */
static inline double tex(double x, double y)
{
    double v = 0, amp = 0.55, sum = 0;
    for (int o = 0, cell = 48; o < 3; o++, cell /= 3, amp *= 0.7) {
        double gx = x / cell, gy = y / cell;
        int ix = (int)floor(gx), iy = (int)floor(gy);
        double fx = gx - ix, fy = gy - iy;
        fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
        double a = hash01(ix, iy, o), b = hash01(ix + 1, iy, o), c = hash01(ix, iy + 1, o), d = hash01(ix + 1, iy + 1, o);
        v += amp * ((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy);
        sum += amp;
    }
    return 255.0 * v / sum;
}


static inline void frame(uint8_t *y, int w, int h, double dx, double dy, double zoom)
{
    double cx = (w - 1) / 2.0, cy = (h - 1) / 2.0;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            double sx = zoom ? cx + (i - cx) / zoom : i - dx, sy = zoom ? cy + (j - cy) / zoom : j - dy;
            y[(size_t)j * w + i] = (uint8_t)lround(tex(sx + 4096, sy + 4096));
        }
}

#endif
