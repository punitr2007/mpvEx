/*
 * mpvEx frame-rate-conversion filter ("svpflow").
 *
 * Emits frames at a fixed output rate. Timing comes from the pure-C state
 * machine in svpflow_timing.c; svp_synthesize() decides what each output tick
 * shows. Until the GPU engine lands it shows the nearer source frame.
 *
 * Pass-through (frames unchanged) when the input rate is unknown or already at
 * or above the requested rate.
 *
 * This file is original work. It is licensed LGPL-2.1-or-later like FFmpeg.
 */

#include <math.h>

#include "libavutil/mathematics.h"
#include "libavutil/opt.h"
#include "libavutil/time.h"
#include "avfilter.h"
#include "filters.h"
#include "video.h"

#include "svpflow_timing.h"

#define MAX_TICKS 512      /* per source interval; longer gaps are capped by the timing core */
#define STATS_PERIOD_US (5 * 1000000)

typedef struct SvpFlowContext {
    const AVClass *class;
    AVRational fps;            /* option: output frame rate */
    int        quality;        /* option: 0 low, 1 medium, 2 high */
    double     scene_threshold;/* option */
    int        mask_static;    /* option */
    int        gpu;            /* option: Vulkan device index */

    SvpTiming  timing;
    int        passthrough;
    AVRational src_rate;       /* input frame rate, may be 0/0 */
    AVFrame   *prev;
    double     prev_time;
    int64_t    frames_seen;
    int64_t    last_pts;       /* last emitted output pts, in 1/fps */
    int64_t    emitted, late;
    int64_t    last_stats_us;
} SvpFlowContext;

#define OFFSET(x) offsetof(SvpFlowContext, x)
#define FLAGS (AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_FILTERING_PARAM)
static const AVOption svpflow_options[] = {
    { "fps", "output frame rate", OFFSET(fps), AV_OPT_TYPE_VIDEO_RATE, { .str = "60" }, 1, INT_MAX, FLAGS },
    { "quality", "analysis quality", OFFSET(quality), AV_OPT_TYPE_INT, { .i64 = 1 }, 0, 2, FLAGS, .unit = "quality" },
        { "low",    NULL, 0, AV_OPT_TYPE_CONST, { .i64 = 0 }, 0, 0, FLAGS, .unit = "quality" },
        { "medium", NULL, 0, AV_OPT_TYPE_CONST, { .i64 = 1 }, 0, 0, FLAGS, .unit = "quality" },
        { "high",   NULL, 0, AV_OPT_TYPE_CONST, { .i64 = 2 }, 0, 0, FLAGS, .unit = "quality" },
    { "scene_threshold", "scene cut sensitivity", OFFSET(scene_threshold), AV_OPT_TYPE_DOUBLE, { .dbl = 0.35 }, 0, 1, FLAGS },
    { "mask_static", "copy static overlays from the nearest frame", OFFSET(mask_static), AV_OPT_TYPE_BOOL, { .i64 = 0 }, 0, 1, FLAGS },
    { "gpu", "Vulkan device index", OFFSET(gpu), AV_OPT_TYPE_INT, { .i64 = 0 }, 0, 16, FLAGS },
    { NULL }
};
AVFILTER_DEFINE_CLASS(svpflow);

static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    SvpFlowContext *s    = ctx->priv;
    AVFilterLink *inlink = ctx->inputs[0];
    FilterLink *il = ff_filter_link(inlink);
    FilterLink *ol = ff_filter_link(outlink);

    s->src_rate = il->frame_rate;
    s->passthrough = s->src_rate.num <= 0 || s->src_rate.den <= 0 ||
                     av_cmp_q(s->src_rate, s->fps) >= 0;
    if (s->passthrough) {
        ol->frame_rate     = il->frame_rate;
        outlink->time_base = inlink->time_base;
        return 0;
    }
    ol->frame_rate     = s->fps;
    outlink->time_base = av_inv_q(s->fps);
    svp_timing_init(&s->timing, s->fps.num, s->fps.den);
    return 0;
}

/* What an output tick shows. Replaced by the GPU engine; for now the nearer source frame. */
static AVFrame *svp_synthesize(SvpFlowContext *s, const AVFrame *prev, const AVFrame *cur,
                               double t, SvpTickKind kind)
{
    const AVFrame *src;
    if (kind == SVP_TICK_COPY_CUR || !prev)
        src = cur;
    else if (kind == SVP_TICK_COPY_PREV)
        src = prev;
    else
        src = t < 0.5 ? prev : cur;
    return av_frame_clone(src);
}

static int emit(AVFilterContext *ctx, const AVFrame *prev, const AVFrame *cur, const SvpTick *tk)
{
    SvpFlowContext *s = ctx->priv;
    AVFrame *out = svp_synthesize(s, prev, cur, tk->t, tk->kind);
    if (!out)
        return AVERROR(ENOMEM);
    out->pts      = tk->out_pts;
    out->pkt_dts  = AV_NOPTS_VALUE;
    out->duration = 1;
    s->last_pts   = tk->out_pts;
    s->emitted++;
    return ff_filter_frame(ctx->outputs[0], out);
}

static void log_stats(AVFilterContext *ctx)
{
    SvpFlowContext *s = ctx->priv;
    int64_t now = av_gettime_relative();
    if (now - s->last_stats_us < STATS_PERIOD_US)
        return;
    s->last_stats_us = now;
    av_log(ctx, s->late ? AV_LOG_WARNING : AV_LOG_VERBOSE,
           "svpflow: late=%"PRId64"/%"PRId64"\n", s->late, s->emitted);
}

static int process(AVFilterContext *ctx, AVFrame *cur)
{
    SvpFlowContext *s = ctx->priv;
    AVFilterLink *inlink = ctx->inputs[0];
    SvpTick ticks[MAX_TICKS];
    double now;
    int n, ret = 0;

    if (cur->pts != AV_NOPTS_VALUE)
        now = cur->pts * av_q2d(inlink->time_base);
    else
        now = s->prev ? s->prev_time + av_q2d(av_inv_q(s->src_rate)) : 0.0;

    n = svp_timing_push(&s->timing, now, ticks, MAX_TICKS);
    for (int i = 0; i < n && ret >= 0; i++)
        ret = emit(ctx, s->prev, cur, &ticks[i]);

    av_frame_free(&s->prev);
    s->prev      = cur;
    s->prev_time = now;
    s->frames_seen++;
    log_stats(ctx);
    return ret;
}

static int flush_tail(AVFilterContext *ctx)
{
    SvpFlowContext *s = ctx->priv;
    SvpTick ticks[MAX_TICKS];
    int n, ret = 0;

    if (s->passthrough || !s->prev || s->frames_seen < 2)   /* single frame: nothing to hold */
        return 0;
    n = svp_timing_flush(&s->timing, ticks, MAX_TICKS);
    for (int i = 0; i < n && ret >= 0; i++)
        ret = emit(ctx, s->prev, s->prev, &ticks[i]);
    return ret;
}

static int activate(AVFilterContext *ctx)
{
    SvpFlowContext *s = ctx->priv;
    AVFilterLink *inlink  = ctx->inputs[0];
    AVFilterLink *outlink = ctx->outputs[0];
    AVFrame *in;
    int64_t status_pts;
    int status, ret;

    FF_FILTER_FORWARD_STATUS_BACK(outlink, inlink);

    ret = ff_inlink_consume_frame(inlink, &in);
    if (ret < 0)
        return ret;
    if (ret > 0) {
        ret = s->passthrough ? ff_filter_frame(outlink, in) : process(ctx, in);
        if (ret < 0)
            return ret;
        if (ff_inlink_queued_frames(inlink))
            ff_filter_set_ready(ctx, 100);
        return 0;
    }

    if (ff_inlink_acknowledge_status(inlink, &status, &status_pts)) {
        if (status == AVERROR_EOF) {
            ret = flush_tail(ctx);
            if (ret < 0)
                return ret;
        }
        if (!s->passthrough && s->emitted)
            status_pts = s->last_pts + 1;
        ff_outlink_set_status(outlink, status, status_pts);
        return 0;
    }

    FF_FILTER_FORWARD_WANTED(outlink, inlink);
    return FFERROR_NOT_READY;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    SvpFlowContext *s = ctx->priv;
    av_frame_free(&s->prev);
}

static const AVFilterPad svpflow_outputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .config_props = config_output,
    },
};

const FFFilter ff_vf_svpflow = {
    .p.name        = "svpflow",
    .p.description = NULL_IF_CONFIG_SMALL("mpvEx motion-compensated frame rate conversion."),
    .p.priv_class  = &svpflow_class,
    .priv_size     = sizeof(SvpFlowContext),
    .uninit        = uninit,
    .activate      = activate,
    FILTER_INPUTS(ff_video_default_filterpad),
    FILTER_OUTPUTS(svpflow_outputs),
};
