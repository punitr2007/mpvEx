/*
 * svpflow timing core: maps irregular source frame times to a fixed output
 * tick grid. Pure C, no libav dependency, so it is unit-testable on the host.
 * Original work, LGPL-2.1-or-later.
 */
#ifndef SVPFLOW_TIMING_H
#define SVPFLOW_TIMING_H

#include <stdint.h>

typedef enum {
    SVP_TICK_INTERP,     /* synthesize between prev and cur at fraction t   */
    SVP_TICK_COPY_PREV,  /* the tick coincides with prev, or prev is held   */
    SVP_TICK_COPY_CUR    /* first frame after a reset: show cur right away  */
} SvpTickKind;

typedef struct {
    int64_t     out_pts;  /* in units of 1/fps */
    double      t;        /* position between prev (0) and cur (1) */
    SvpTickKind kind;
} SvpTick;

#define SVP_TIMING_WINDOW 8

typedef struct SvpTiming {
    int     fps_num, fps_den;
    double  fps;
    int     have_prev;
    double  prev_time;
    double  anchor;
    int64_t base_pts;
    int64_t next_n;                      /* next grid index to emit */
    double  deltas[SVP_TIMING_WINDOW];
    int     ndeltas, dhead;
} SvpTiming;

void svp_timing_init(SvpTiming *s, int fps_num, int fps_den);
void svp_timing_reset(SvpTiming *s);

/* Feed the time (seconds) of the next source frame. Writes the ticks that fall
 * in the interval ending at this frame and returns how many (at most max_out). */
int  svp_timing_push(SvpTiming *s, double src_time, SvpTick *out, int max_out);

/* End of stream: hold the last frame for one source interval. */
int  svp_timing_flush(SvpTiming *s, SvpTick *out, int max_out);

#endif
