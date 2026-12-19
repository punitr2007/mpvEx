/*
 * mpvEx frame-rate-conversion filter ("svpflow").
 *
 * Emits frames at a fixed output rate. Timing comes from the pure-C state
 * machine in svpflow_timing.c; tick_frame() decides what each output tick
 * shows: a source frame, or a frame synthesized by the Vulkan engine (svpflow_gpu.c).
 *
 * Pipelined: when source frame N arrives, the frames of interval [N-2, N-1] (synthesized on the GPU while N was
 * being decoded) are emitted, then the GPU work for [N-1, N] is submitted without waiting. This adds one source
 * frame of latency but keeps the GPU work off mpv's filter step; timestamps are unchanged.
 *
 * Pass-through (frames unchanged) when the input rate is unknown or already at
 * or above the requested rate, or when the GPU engine cannot start. If the GPU
 * fails while playing, interpolated ticks show the nearer source frame instead.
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

#include "libavutil/pixdesc.h"
#include "svpflow_timing.h"
#include "svpflow_gpu.h"

#define MAX_TICKS 512      /* per source interval; longer gaps are capped by the timing core */
#define STATS_PERIOD_US (5 * 1000000)

typedef struct SvpFlowContext {
    const AVClass *class;
    AVRational fps;            /* option: output frame rate */
    int        quality;        /* option: 0 low, 1 medium, 2 high */
    double     scene_threshold;/* option */
    int        mask_static;    /* option */
    int        gpu_index;      /* option: Vulkan device index */

    SvpTiming  timing;
    int        passthrough;
    SvpGpu    *gpu;
    int        gpu_failed;     /* engine lost mid-stream: interpolated ticks show the nearer frame */
    int        cur_slot;       /* GPU slot holding the most recent source frame; the other holds prev */
    /* the interval being synthesized on the GPU */
    SvpTick    pend[MAX_TICKS];
    int        pend_slot[MAX_TICKS];  /* GPU output slot of an interpolated tick, -1: show the nearer source frame */
    int        npend;
    int        pend_gpu;              /* a GPU job was submitted for the pending interval */
    AVFrame   *pend_prev, *pend_cur;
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
    { "scene_threshold", "scene cut sensitivity", OFFSET(scene_threshold), AV_OPT_TYPE_DOUBLE, { .dbl = 0.55 }, 0, 1, FLAGS },
    { "mask_static", "copy static overlays from the nearest frame", OFFSET(mask_static), AV_OPT_TYPE_BOOL, { .i64 = 0 }, 0, 1, FLAGS },
    { "gpu", "Vulkan device index", OFFSET(gpu_index), AV_OPT_TYPE_INT, { .i64 = 0 }, 0, 16, FLAGS },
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
    SvpPixFmt gf;
    switch (outlink->format) {
    case AV_PIX_FMT_NV12:        gf = SVP_PIX_NV12;       break;
    case AV_PIX_FMT_P010LE:      gf = SVP_PIX_P010;       break;
    case AV_PIX_FMT_YUV420P:     gf = SVP_PIX_YUV420P;    break;
    case AV_PIX_FMT_YUV420P10LE: gf = SVP_PIX_YUV420P10;  break;
    default:                     gf = SVP_PIX_NV12;       break;
    }
    s->gpu = svp_gpu_create(s->gpu_index, inlink->w, inlink->h, gf);
    if (!s->gpu) {
        av_log(ctx, AV_LOG_WARNING, "svpflow: GPU engine unavailable (%s), passing frames through\n", svp_gpu_last_error());
        s->passthrough     = 1;
        ol->frame_rate     = il->frame_rate;
        outlink->time_base = inlink->time_base;
        return 0;
    }
    ol->frame_rate     = s->fps;
    outlink->time_base = av_inv_q(s->fps);
    svp_timing_init(&s->timing, s->fps.num, s->fps.den);
    return 0;
}

static AVFrame *new_like(const AVFrame *ref)
{
    AVFrame *o = av_frame_alloc();
    if (!o)
        return NULL;
    o->format = ref->format; o->width = ref->width; o->height = ref->height;
    if (av_frame_get_buffer(o, 0) < 0 || av_frame_copy_props(o, ref) < 0)
        av_frame_free(&o);
    return o;
}

/* What an output tick shows: a source frame, or a synthesized frame from GPU output slot `slot`. */
static AVFrame *tick_frame(SvpFlowContext *s, const AVFrame *prev, const AVFrame *cur, const SvpTick *tk, int slot, int use_gpu)
{
    const AVFrame *src;
    if (tk->kind == SVP_TICK_COPY_CUR || !prev) {
        src = cur;
    } else if (tk->kind == SVP_TICK_COPY_PREV) {
        src = prev;
    } else {
        src = tk->t < 0.5 ? prev : cur;                       /* nearest frame: scene cuts, GPU trouble */
        if (use_gpu && slot >= 0) {
            AVFrame *o = new_like(cur);
            if (o && svp_gpu_download(s->gpu, slot, o->data, o->linesize) == 0)
                return o;
            av_frame_free(&o);
        }
    }
    return av_frame_clone(src);
}

static int emit_frame(AVFilterContext *ctx, AVFrame *out, const SvpTick *tk)
{
    SvpFlowContext *s = ctx->priv;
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

/* Emits the frames of the pending interval, waiting for its GPU job first (normally already finished: it had a whole
 * source frame interval to run). */
static int complete_pending(AVFilterContext *ctx)
{
    SvpFlowContext *s = ctx->priv;
    int ret = 0, use_gpu = 0;
    if (!s->npend)
        return 0;
    if (s->pend_gpu) {
        int64_t t0 = av_gettime_relative();
        if (svp_gpu_wait(s->gpu) < 0) {
            if (svp_gpu_lost(s->gpu)) {
                s->gpu_failed = 1;
                av_log(ctx, AV_LOG_WARNING, "svpflow: GPU lost, interpolating by nearest frame\n");
            }
        } else {
            use_gpu = !svp_gpu_scene_cut(s->gpu, s->scene_threshold);
        }
        if (av_gettime_relative() - t0 > 2000)
            s->late++;                                          /* the GPU had not finished within a source interval */
    }
    for (int i = 0; i < s->npend; i++) {
        int r = emit_frame(ctx, tick_frame(s, s->pend_prev, s->pend_cur, &s->pend[i], s->pend_slot[i], use_gpu), &s->pend[i]);
        if (r < 0 && ret >= 0)
            ret = r;
    }
    s->npend = 0;
    s->pend_gpu = 0;
    av_frame_free(&s->pend_prev);
    av_frame_free(&s->pend_cur);
    return ret;
}

static int process(AVFilterContext *ctx, AVFrame *cur)
{
    SvpFlowContext *s = ctx->priv;
    AVFilterLink *inlink = ctx->inputs[0];
    SvpTick ticks[MAX_TICKS];
    double now, ts[SVP_MAX_INTERVAL_FRAMES];
    int outs[SVP_MAX_INTERVAL_FRAMES], n, nint = 0, ret;

    if (cur->pts != AV_NOPTS_VALUE)
        now = cur->pts * av_q2d(inlink->time_base);
    else
        now = s->prev ? s->prev_time + av_q2d(av_inv_q(s->src_rate)) : 0.0;

    ret = complete_pending(ctx);                              /* also leaves the GPU idle for the upload below */
    if (ret < 0) {
        av_frame_free(&cur);
        return ret;
    }

    int ns = s->cur_slot ^ 1;                                 /* the new frame goes into the slot that does not hold prev */
    if (s->gpu && !s->gpu_failed && svp_gpu_upload(s->gpu, ns, (const uint8_t *const *)cur->data, cur->linesize) < 0) {
        s->gpu_failed = svp_gpu_lost(s->gpu);
        av_log(ctx, AV_LOG_WARNING, "svpflow: GPU upload failed, interpolating by nearest frame\n");
    }
    s->cur_slot = ns;

    n = svp_timing_push(&s->timing, now, ticks, MAX_TICKS);
    if (n && ticks[0].kind == SVP_TICK_COPY_CUR && s->gpu)
        svp_gpu_reset_state(s->gpu);                            /* a restart of the timeline forgets the motion history */

    for (int i = 0; i < n; i++) {                             /* interpolated ticks get GPU output slots 2, 3, ... */
        s->pend[i] = ticks[i];
        s->pend_slot[i] = -1;
        if (ticks[i].kind == SVP_TICK_INTERP && nint < SVP_MAX_INTERVAL_FRAMES) {
            ts[nint] = ticks[i].t;
            outs[nint] = 2 + nint;
            s->pend_slot[i] = outs[nint++];
        }
    }
    s->npend = n;
    s->pend_gpu = 0;
    if (nint && s->prev && s->gpu && !s->gpu_failed) {
        if (svp_gpu_submit_interval(s->gpu, ns ^ 1, ns, s->quality, s->mask_static, ts, outs, nint) == 0)
            s->pend_gpu = 1;
        else if (svp_gpu_lost(s->gpu))
            s->gpu_failed = 1;
    }
    s->pend_prev = s->prev ? av_frame_clone(s->prev) : NULL;
    s->pend_cur  = av_frame_clone(cur);
    if (!s->pend_gpu)
        ret = complete_pending(ctx);                          /* nothing to wait for: emit now */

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
    int n, ret = complete_pending(ctx);

    if (ret < 0 || s->passthrough || !s->prev || s->frames_seen < 2)   /* single frame: nothing to hold */
        return ret;
    n = svp_timing_flush(&s->timing, ticks, MAX_TICKS);
    for (int i = 0; i < n && ret >= 0; i++)
        ret = emit_frame(ctx, tick_frame(s, s->prev, s->prev, &ticks[i], -1, 0), &ticks[i]);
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
    if (s->pend_gpu)
        svp_gpu_wait(s->gpu);
    av_frame_free(&s->pend_prev);
    av_frame_free(&s->pend_cur);
    av_frame_free(&s->prev);
    svp_gpu_destroy(s->gpu);
    s->gpu = NULL;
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
    FILTER_PIXFMTS(AV_PIX_FMT_NV12, AV_PIX_FMT_P010LE, AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE),
};
