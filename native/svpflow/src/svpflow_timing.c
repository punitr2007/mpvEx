/* svpflow timing core. Original work, LGPL-2.1-or-later. */
#include <math.h>
#include <string.h>
#include "svpflow_timing.h"

#define EPS 1e-6   /* seconds: ticks this close to a source frame are that frame */

void svp_timing_init(SvpTiming *s, int fps_num, int fps_den)
{
    memset(s, 0, sizeof(*s));
    s->fps_num = fps_num;
    s->fps_den = fps_den;
    s->fps     = (double)fps_num / (double)fps_den;
}

void svp_timing_reset(SvpTiming *s)
{
    s->have_prev = 0;
    s->ndeltas   = 0;
    s->dhead     = 0;
    s->next_n    = 0;
}

static double tick_time(const SvpTiming *s, int64_t n)
{
    return s->anchor + (double)n / s->fps;
}

static double median_delta(const SvpTiming *s)
{
    double v[SVP_TIMING_WINDOW];
    int n = s->ndeltas;
    if (n == 0)
        return 0.0;
    memcpy(v, s->deltas, n * sizeof(double));
    for (int i = 1; i < n; i++) {           /* insertion sort, n <= 8 */
        double x = v[i]; int j = i - 1;
        while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
        v[j + 1] = x;
    }
    return v[n / 2];
}

static void start(SvpTiming *s, double time, SvpTick *out)
{
    s->have_prev = 1;
    s->prev_time = time;
    s->anchor    = time;
    s->base_pts  = llround(time * s->fps);
    s->next_n    = 1;
    s->ndeltas   = 0;
    s->dhead     = 0;
    out->out_pts = s->base_pts;
    out->t       = 0.0;
    out->kind    = SVP_TICK_COPY_CUR;
}

int svp_timing_push(SvpTiming *s, double src_time, SvpTick *out, int max_out)
{
    int n = 0;
    double dt, med;

    if (max_out < 1)
        return 0;
    if (!s->have_prev) {
        start(s, src_time, &out[0]);
        return 1;
    }
    dt = src_time - s->prev_time;
    if (fabs(dt) < EPS)                      /* duplicate timestamp */
        return 0;
    if (dt < 0) {                            /* backwards: restart the grid here */
        start(s, src_time, &out[0]);
        return 1;
    }

    med = median_delta(s);
    int gap = s->ndeltas >= 3 && dt > 4.0 * med;

    while (tick_time(s, s->next_n) < src_time - EPS) {
        double tt = tick_time(s, s->next_n);
        double t  = (tt - s->prev_time) / dt;
        if (n < max_out) {
            out[n].out_pts = s->base_pts + s->next_n;
            if (gap || t < EPS) {
                out[n].t = 0.0; out[n].kind = SVP_TICK_COPY_PREV;
            } else {
                out[n].t = t;   out[n].kind = SVP_TICK_INTERP;
            }
            n++;
        }
        s->next_n++;
    }

    if (!gap) {                              /* gaps do not pollute the median */
        s->deltas[s->dhead] = dt;
        s->dhead = (s->dhead + 1) % SVP_TIMING_WINDOW;
        if (s->ndeltas < SVP_TIMING_WINDOW) s->ndeltas++;
    }
    s->prev_time = src_time;
    return n;
}

int svp_timing_flush(SvpTiming *s, SvpTick *out, int max_out)
{
    int n = 0;
    double end;
    if (!s->have_prev)
        return 0;
    end = s->prev_time + (s->ndeltas ? median_delta(s) : 1.0 / s->fps);
    while (n < max_out && tick_time(s, s->next_n) < end - EPS) {
        out[n].out_pts = s->base_pts + s->next_n;
        out[n].t       = 0.0;
        out[n].kind    = SVP_TICK_COPY_PREV;
        n++; s->next_n++;
    }
    return n;
}
