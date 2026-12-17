/*
 * mpvEx frame-rate-conversion filter ("svpflow"), SPIKE STUB.
 *
 * Emits frames at a fixed output rate. For every output tick k that falls
 * between two source frames (prev, cur) it computes the temporal position
 * t in [0,1) and hands (prev, cur, t) to synthesize(). The stub picks the
 * nearer source frame; the real engine will replace synthesize() with a GPU
 * pyramid motion search + motion-compensated blend.
 *
 * This file is original work. It is licensed LGPL-2.1-or-later like FFmpeg.
 */

#include <math.h>

#include "libavutil/mathematics.h"
#include "libavutil/opt.h"
#include "avfilter.h"
#include "filters.h"
#include "video.h"

typedef struct SvpFlowContext {
    const AVClass *class;
    AVRational fps;          /* requested output frame rate */

    AVFrame *prev;
    double   prev_pos;       /* prev pts, in output-frame units */
    int64_t  next_k;         /* next output tick to emit */
    int      have_next_k;
    int64_t  emitted;
} SvpFlowContext;

#define OFFSET(x) offsetof(SvpFlowContext, x)
#define FLAGS (AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_FILTERING_PARAM)
static const AVOption svpflow_options[] = {
    { "fps", "output frame rate", OFFSET(fps), AV_OPT_TYPE_VIDEO_RATE, { .str = "60" }, 1, INT_MAX, FLAGS },
    { NULL }
};
AVFILTER_DEFINE_CLASS(svpflow);

static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    SvpFlowContext *s = ctx->priv;
    FilterLink *ol = ff_filter_link(outlink);

    ol->frame_rate = s->fps;
    outlink->time_base  = av_inv_q(s->fps);
    return 0;
}

/* Stub: nearest neighbour. Real engine: motion-compensated synthesis at t. */
static AVFrame *synthesize(SvpFlowContext *s, const AVFrame *prev, const AVFrame *cur, double t)
{
    return av_frame_clone(t < 0.5 ? prev : cur);
}

static int process(AVFilterContext *ctx, AVFrame *cur)
{
    SvpFlowContext *s = ctx->priv;
    AVFilterLink *inlink  = ctx->inputs[0];
    AVFilterLink *outlink = ctx->outputs[0];
    double cur_pos = cur->pts * av_q2d(inlink->time_base) * av_q2d(s->fps);
    int ret;

    if (!s->prev) {
        s->prev     = cur;
        s->prev_pos = cur_pos;
        s->next_k   = (int64_t)ceil(cur_pos);
        return 0;
    }

    while ((double)s->next_k < cur_pos) {
        double t = (s->next_k - s->prev_pos) / (cur_pos - s->prev_pos);
        AVFrame *out = synthesize(s, s->prev, cur, t < 0 ? 0 : t);
        if (!out) { av_frame_free(&cur); return AVERROR(ENOMEM); }
        out->pts       = s->next_k;
        out->duration  = 1;
        out->pkt_dts   = AV_NOPTS_VALUE;
        s->next_k++;
        s->emitted++;
        ret = ff_filter_frame(outlink, out);
        if (ret < 0) { av_frame_free(&cur); return ret; }
    }

    av_frame_free(&s->prev);
    s->prev     = cur;
    s->prev_pos = cur_pos;
    return 0;
}

static int activate(AVFilterContext *ctx)
{
    AVFilterLink *inlink  = ctx->inputs[0];
    AVFilterLink *outlink = ctx->outputs[0];
    AVFrame *in;
    int ret;

    FF_FILTER_FORWARD_STATUS_BACK(outlink, inlink);

    ret = ff_inlink_consume_frame(inlink, &in);
    if (ret < 0)
        return ret;
    if (ret > 0) {
        ret = process(ctx, in);
        if (ret < 0)
            return ret;
        if (ff_inlink_queued_frames(inlink))
            ff_filter_set_ready(ctx, 100);
        return 0;
    }

    FF_FILTER_FORWARD_STATUS(inlink, outlink);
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
    .p.description = NULL_IF_CONFIG_SMALL("mpvEx motion-compensated frame rate conversion (spike stub)."),
    .p.priv_class  = &svpflow_class,
    .priv_size     = sizeof(SvpFlowContext),
    .uninit        = uninit,
    .activate      = activate,
    FILTER_INPUTS(ff_video_default_filterpad),
    FILTER_OUTPUTS(svpflow_outputs),
};
