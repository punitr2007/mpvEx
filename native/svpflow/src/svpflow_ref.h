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

/* Analysis presets. The finest matched level is half resolution for low/medium (8x8 blocks there cover 16x16 source
 * pixels, as SVP does by default) and full resolution for high; the field is then expanded to the full-resolution
 * 8x8 grid that cleanup and synthesis use.
 *   low:    3 levels, matched down to level 1
 *   medium: 3 levels, searched down to level 1 (sub-pixel there, range +-32 px), then a light full-resolution pass
 *           in which each 8x8 block only chooses among its parent vectors and zero (keeps small objects)
 *   high:   4 levels, matched down to level 0
 * Fewer levels if the coarsest would drop below 32 pixels. */
static inline int svp_finest_level(int quality) { return quality >= 2 ? 0 : 1; }
/* last level matched: medium adds the light pass at level 0, low stops at level 1 and expands */
static inline int svp_last_level(int quality) { return quality == 0 ? 1 : 0; }

static inline int svp_pyr_levels(int w, int h, int quality)
{
    int n = quality <= 1 ? 3 : 4;
    int lw = w, lh = h;
    for (int l = 1; l < n; l++) {
        int nw = (lw + 1) / 2, nh = (lh + 1) / 2;
        if (nw < 32 || nh < 32)
            return l;
        lw = nw; lh = nh;
    }
    return n;
}

static inline int svp_level_dim(int d, int level)  { while (level-- > 0) d = (d + 1) / 2; return d; }
/* block size used when matching `level` with finest matched level `fl` */
static inline int svp_block_size_at(int level, int fl) { return level <= fl ? 8 : 16; }
static inline int svp_grid_dim_b(int d, int level, int B) { return (svp_level_dim(d, level) + B - 1) / B; }
/* the full-resolution 8x8 output grid */
static inline int svp_grid_dim(int d, int level)   { return svp_grid_dim_b(d, level, 8); }

/* Forward vectors of `prev` blocks into `cur`, on the finest (8x8) grid, quarter-pixel units.
 * Arrays hold svp_grid_dim(w,0) * svp_grid_dim(h,0) entries, row-major. Luma planes are tight (pitch = w). */
void svp_ref_match(const uint8_t *prev, const uint8_t *cur, int w, int h, int quality, int16_t *vx, int16_t *vy);

#endif
