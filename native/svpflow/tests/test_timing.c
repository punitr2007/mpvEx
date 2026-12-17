#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/svpflow_timing.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
#define NMAX 4096

static void test_24p_to_60(void)
{
    SvpTiming s; SvpTick t[NMAX]; int64_t last = -1; int total = 0;
    svp_timing_init(&s, 60, 1);
    for (int i = 0; i < 100; i++) {
        int n = svp_timing_push(&s, i * 1001.0 / 24000.0, t, NMAX);
        for (int k = 0; k < n; k++) {
            if (last >= 0) CHECK(t[k].out_pts == last + 1);
            last = t[k].out_pts; total++;
            CHECK(t[k].t >= 0.0 && t[k].t < 1.0);
        }
    }
    CHECK(total == (int)floor(99 * 1001.0 / 24000.0 * 60) + 1);
}

static void test_cadence_5_2(void)
{
    SvpTiming s; SvpTick t[NMAX]; static double ts[2000]; static int exact[2000]; int total = 0;
    svp_timing_init(&s, 60000, 1001);
    for (int i = 0; i < 420 && total < 1000; i++) {
        int n = svp_timing_push(&s, i * 1001.0 / 24000.0, t, NMAX);
        for (int k = 0; k < n; k++) { ts[total] = t[k].t; exact[total] = t[k].kind != SVP_TICK_INTERP; total++; }
    }
    CHECK(total >= 1000);
    static const double cycle[5] = { 0.0, 0.4, 0.8, 0.2, 0.6 };
    for (int i = 0; i < 1000; i++) {
        CHECK(fabs(ts[i] - cycle[i % 5]) < 1e-6);
        CHECK(exact[i] == (i % 5 == 0));
    }
}

static void test_anchor_after_reset(void)
{
    SvpTiming s; SvpTick t[NMAX];
    svp_timing_init(&s, 60, 1);
    svp_timing_push(&s, 10.0, t, NMAX); svp_timing_push(&s, 10.0 + 1.0 / 24, t, NMAX);
    svp_timing_reset(&s);
    int n = svp_timing_push(&s, 20.123, t, NMAX);
    CHECK(n == 1 && t[0].kind == SVP_TICK_COPY_CUR && t[0].out_pts == llround(20.123 * 60));
    n = svp_timing_push(&s, 20.123 + 1.0 / 24, t, NMAX);
    CHECK(n == 2 && t[0].out_pts == llround(20.123 * 60) + 1 && t[1].out_pts == llround(20.123 * 60) + 2);
    CHECK(t[0].kind == SVP_TICK_INTERP);
}

static void test_vfr_gap(void)
{
    SvpTiming s; SvpTick t[NMAX];
    svp_timing_init(&s, 60, 1);
    double now = 0;
    for (int i = 0; i < 8; i++, now += 1.0 / 24) svp_timing_push(&s, now, t, NMAX);
    int n = svp_timing_push(&s, now + 1.0, t, NMAX);
    CHECK(n > 0);
    for (int k = 0; k < n; k++) CHECK(t[k].kind == SVP_TICK_COPY_PREV);
    now += 1.0;
    n = svp_timing_push(&s, now + 1.0 / 24, t, NMAX);
    int interp = 0; for (int k = 0; k < n; k++) interp += t[k].kind == SVP_TICK_INTERP;
    CHECK(interp > 0);
}

static void test_duplicate_pts(void)
{
    SvpTiming s; SvpTick t[NMAX];
    svp_timing_init(&s, 60, 1);
    svp_timing_push(&s, 1.0, t, NMAX); svp_timing_push(&s, 1.0 + 1.0 / 24, t, NMAX);
    CHECK(svp_timing_push(&s, 1.0 + 1.0 / 24, t, NMAX) == 0);
}

static void test_backwards_pts(void)
{
    SvpTiming s; SvpTick t[NMAX];
    svp_timing_init(&s, 60, 1);
    svp_timing_push(&s, 1.0, t, NMAX); svp_timing_push(&s, 1.04, t, NMAX);
    int n = svp_timing_push(&s, 0.5, t, NMAX);
    CHECK(n == 1 && t[0].kind == SVP_TICK_COPY_CUR && t[0].out_pts == llround(0.5 * 60));
}

static void test_flush_emits_last(void)
{
    SvpTiming s; SvpTick t[NMAX]; int64_t last = -1; double t_last = 0;
    svp_timing_init(&s, 60, 1);
    for (int i = 0; i < 10; i++) {
        t_last = i / 24.0;
        int n = svp_timing_push(&s, t_last, t, NMAX);
        if (n) last = t[n - 1].out_pts;
    }
    int n = svp_timing_flush(&s, t, NMAX);
    CHECK(n >= 2);
    for (int k = 0; k < n; k++) {
        CHECK(t[k].kind == SVP_TICK_COPY_PREV);
        CHECK(t[k].out_pts == last + 1 + k);
        CHECK(t[k].out_pts / 60.0 < t_last + 1.0 / 24 + 1e-6);
    }
    CHECK(svp_timing_flush(&s, t, NMAX) == 0);
}

static void test_source_faster_than_target(void)
{
    SvpTiming s; SvpTick t[NMAX]; int64_t last = -1;
    svp_timing_init(&s, 60, 1);
    for (int i = 0; i < 600; i++) {
        int n = svp_timing_push(&s, i / 120.0, t, NMAX);
        for (int k = 0; k < n; k++) {
            if (last >= 0) CHECK(t[k].out_pts == last + 1);
            last = t[k].out_pts;
            CHECK(t[k].t >= 0.0 && t[k].t < 1.0);
        }
    }
    CHECK(last >= 299);
}

int main(void)
{
    test_24p_to_60(); test_cadence_5_2(); test_anchor_after_reset(); test_vfr_gap();
    test_duplicate_pts(); test_backwards_pts(); test_flush_emits_last(); test_source_faster_than_target();
    puts("ALL PASS (8 tests)");
    return 0;
}
