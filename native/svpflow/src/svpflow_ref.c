/* CPU reference block matcher. Original work, LGPL-2.1-or-later. Mirrors shaders/match.comp exactly. */
#include <stdlib.h>
#include <string.h>
#include "svpflow_ref.h"

typedef struct { int w, h; uint8_t *p; } Img;
typedef struct { int x, y; } V;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int absi(int v) { return v < 0 ? -v : v; }

static Img down(const Img *s)
{
    Img d = { (s->w + 1) / 2, (s->h + 1) / 2, NULL };
    d.p = malloc((size_t)d.w * d.h);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) {
            int x1 = x * 2 + 1 < s->w ? x * 2 + 1 : s->w - 1, y1 = y * 2 + 1 < s->h ? y * 2 + 1 : s->h - 1;
            d.p[(size_t)y * d.w + x] = (uint8_t)((s->p[(size_t)(y * 2) * s->w + x * 2] + s->p[(size_t)(y * 2) * s->w + x1] +
                                                   s->p[(size_t)y1 * s->w + x * 2] + s->p[(size_t)y1 * s->w + x1] + 2) >> 2);
        }
    return d;
}

/* reference sample at (x,y) displaced by v (quarter pixels), bilinear, edge-clamped */
static int refsample(const Img *r, int x, int y, V v)
{
    int ix = x + (v.x >> 2), iy = y + (v.y >> 2), fx = v.x & 3, fy = v.y & 3;
    int x0 = clampi(ix, 0, r->w - 1), y0 = clampi(iy, 0, r->h - 1);
    if (!fx && !fy)
        return r->p[(size_t)y0 * r->w + x0];
    int x1 = clampi(ix + 1, 0, r->w - 1), y1 = clampi(iy + 1, 0, r->h - 1);
    int p00 = r->p[(size_t)y0 * r->w + x0], p10 = r->p[(size_t)y0 * r->w + x1];
    int p01 = r->p[(size_t)y1 * r->w + x0], p11 = r->p[(size_t)y1 * r->w + x1];
    return ((4 - fx) * (4 - fy) * p00 + fx * (4 - fy) * p10 + (4 - fx) * fy * p01 + fx * fy * p11 + 8) >> 4;
}

static int cost(const Img *s, const Img *r, int B, int x0, int y0, V v, V pref)
{
    int sad = 0;
    for (int j = 0; j < B; j += 2)                      /* every second row, counted twice: half the work, same quality */
        for (int i = 0; i < B; i++) {
            int x = x0 + i < s->w ? x0 + i : s->w - 1, y = y0 + j < s->h ? y0 + j : s->h - 1;
            sad += 2 * absi(s->p[(size_t)y * s->w + x] - refsample(r, x, y, v));
        }
    return sad + ((B * (absi(v.x - pref.x) + absi(v.y - pref.y))) >> 2);
}

static const int NX[8] = { -1, 0, 1, -1, 1, -1, 0, 1 }, NY[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

void svp_ref_match(const uint8_t *prev, const uint8_t *cur, int w, int h, int quality, int16_t *vx, int16_t *vy)
{
    int nl = svp_pyr_levels(w, h, quality), fl = svp_finest_level(quality), last = svp_last_level(quality);
    if (fl > nl - 1) fl = nl - 1;
    if (last > fl) last = fl;
    Img sp[SVP_MAX_LEVELS], rp[SVP_MAX_LEVELS];
    sp[0] = (Img){ w, h, malloc((size_t)w * h) }; memcpy(sp[0].p, prev, (size_t)w * h);
    rp[0] = (Img){ w, h, malloc((size_t)w * h) }; memcpy(rp[0].p, cur, (size_t)w * h);
    for (int l = 1; l < nl; l++) { sp[l] = down(&sp[l - 1]); rp[l] = down(&rp[l - 1]); }

    V *parent = NULL; int pbw = 0, pbh = 0;
    for (int l = nl - 1; l >= last; l--) {
        int light = l < fl;                 /* the light pass below the finest searched level */
        int B = svp_block_size_at(l, fl), bw = svp_grid_dim_b(w, l, B), bh = svp_grid_dim_b(h, l, B);
        V *field = malloc((size_t)bw * bh * sizeof(V));
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                int x0 = bx * B, y0 = by * B;
                V best = { 0, 0 }, pref = { 0, 0 };
                int bestc;
                if (l == nl - 1) {
                    bestc = cost(&sp[l], &rp[l], B, x0, y0, best, pref);
                    for (int dy = -SVP_SEARCH_R; dy <= SVP_SEARCH_R; dy++)
                        for (int dx = -SVP_SEARCH_R; dx <= SVP_SEARCH_R; dx++) {
                            V v = { dx * 4, dy * 4 };
                            int c = cost(&sp[l], &rp[l], B, x0, y0, v, pref);
                            if (c < bestc) { bestc = c; best = v; }
                        }
                } else {
                    int pB = svp_block_size_at(l + 1, fl);
                    int px = (x0 + B / 2) >> 1, py = (y0 + B / 2) >> 1;
                    int pbx = px / pB < pbw - 1 ? px / pB : pbw - 1, pby = py / pB < pbh - 1 ? py / pB : pbh - 1;
                    int dxq = (px % pB) < pB / 2 ? -1 : 1, dyq = (py % pB) < pB / 2 ? -1 : 1;
                    int qx = clampi(pbx + dxq, 0, pbw - 1), qy = clampi(pby + dyq, 0, pbh - 1);
                    V cand[5] = { parent[pby * pbw + pbx], parent[pby * pbw + qx], parent[qy * pbw + pbx], parent[qy * pbw + qx], { 0, 0 } };
                    for (int i = 0; i < 4; i++) { cand[i].x *= 2; cand[i].y *= 2; }
                    pref = cand[0]; best = cand[0];
                    bestc = cost(&sp[l], &rp[l], B, x0, y0, best, pref);
                    for (int i = 1; i < 5; i++) {
                        int c = cost(&sp[l], &rp[l], B, x0, y0, cand[i], pref);
                        if (c < bestc) { bestc = c; best = cand[i]; }
                    }
                    for (int it = 0; it < 4 && !light; it++) {
                        V c0 = best; int cb = bestc;
                        for (int n = 0; n < 8; n++) {
                            V v = { best.x + NX[n] * 4, best.y + NY[n] * 4 };
                            int c = cost(&sp[l], &rp[l], B, x0, y0, v, pref);
                            if (c < cb) { cb = c; c0 = v; }
                        }
                        if (cb < bestc) { best = c0; bestc = cb; } else break;
                    }
                }
                if (l == fl) {                      /* half- then quarter-pixel refinement at the finest matched level */
                    V c0 = best; int cb = bestc;
                    for (int n = 0; n < 8; n++) {
                        V v = { best.x + NX[n] * 2, best.y + NY[n] * 2 };
                        int c = cost(&sp[l], &rp[l], B, x0, y0, v, pref);
                        if (c < cb) { cb = c; c0 = v; }
                    }
                    best = c0; bestc = cb;
                    for (int n = 0; n < 8; n++) {   /* quarter-pixel refinement */
                        V v = { best.x + NX[n], best.y + NY[n] };
                        int c = cost(&sp[l], &rp[l], B, x0, y0, v, pref);
                        if (c < cb) { cb = c; c0 = v; }
                    }
                    best = c0;
                }
                field[by * bw + bx] = best;
            }
        free(parent); parent = field; pbw = bw; pbh = bh;
    }
    /* expand the finest matched field to the full-resolution 8x8 grid (identity when fl == 0) */
    int ow = svp_grid_dim(w, 0), oh = svp_grid_dim(h, 0), scale = 1 << last;
    for (int by = 0; by < oh; by++)
        for (int bx = 0; bx < ow; bx++) {
            int px = (bx * 8 + 4) >> last, py = (by * 8 + 4) >> last;
            int qx = px / 8 < pbw - 1 ? px / 8 : pbw - 1, qy = py / 8 < pbh - 1 ? py / 8 : pbh - 1;
            V v = parent[qy * pbw + qx];
            vx[by * ow + bx] = (int16_t)(v.x * scale); vy[by * ow + bx] = (int16_t)(v.y * scale);
        }
    free(parent);
    for (int l = 0; l < nl; l++) { free(sp[l].p); free(rp[l].p); }
}
