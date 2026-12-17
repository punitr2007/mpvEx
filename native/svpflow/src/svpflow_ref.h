/*
 * CPU reference for the GPU block matcher, plus the constants both share.
 * The GPU shaders and svp_ref_match() implement the same integer algorithm, so their results
 * can be compared block for block. Original work, LGPL-2.1-or-later.
 */
#ifndef SVPFLOW_REF_H
#define SVPFLOW_REF_H

#include <stdint.h>

#define SVP_MAX_LEVELS 4
#define SVP_SEARCH_R   8      /* exhaustive radius (pixels) at the coarsest level */

/* Pyramid depth: low 2, medium 3, high 4 levels, fewer if the coarsest level would drop below 32 pixels. */
static inline int svp_pyr_levels(int w, int h, int quality)
{
    int n = 2 + (quality < 0 ? 0 : quality > 2 ? 2 : quality);
    int lw = w, lh = h;
    for (int l = 1; l < n; l++) {
        int nw = (lw + 1) / 2, nh = (lh + 1) / 2;
        if (nw < 32 || nh < 32)
            return l;
        lw = nw; lh = nh;
    }
    return n;
}

static inline int svp_block_size(int level)        { return level == 0 ? 8 : 16; }
static inline int svp_level_dim(int d, int level)  { while (level-- > 0) d = (d + 1) / 2; return d; }
static inline int svp_grid_dim(int d, int level)   { int b = svp_block_size(level); return (svp_level_dim(d, level) + b - 1) / b; }

/* Forward vectors of `prev` blocks into `cur`, on the finest (8x8) grid, quarter-pixel units.
 * Arrays hold svp_grid_dim(w,0) * svp_grid_dim(h,0) entries, row-major. Luma planes are tight (pitch = w). */
void svp_ref_match(const uint8_t *prev, const uint8_t *cur, int w, int h, int quality, int16_t *vx, int16_t *vy);

#endif
