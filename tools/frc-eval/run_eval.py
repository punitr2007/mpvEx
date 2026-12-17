#!/usr/bin/env python3
"""Decimate-and-reconstruct evaluation of frame-rate converters (dev-only).

A 120 fps master clip with known motion is decimated to the source rate (every 5th frame for 24 fps,
every 4th for 30 fps). An engine rebuilds 60 fps; ground truth is every 2nd master frame.
Only frames that do not coincide with an input frame are scored.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

import numpy as np

from metrics import epe, psnr, ssim, temporal_consistency  # noqa: F401  (epe reported by engines with vectors)
from synth_clips import KINDS, make_clip

ENGINES = ["nearest", "blend", "minterpolate", "svpflow"]
HOST_FFMPEG = os.path.expanduser("~/Local_Codebase/Projects/libmpv-build/host-ffmpeg/bin/ffmpeg")
MINTERPOLATE = "minterpolate=fps=60:mi_mode=mci:mc_mode=aobmc:vsbmc=1"


def _via_ffmpeg(ffmpeg, vf, inputs, src_fps):
    h, w = inputs.shape[1:3]
    with tempfile.TemporaryDirectory() as d:
        raw_in, raw_out = os.path.join(d, "in.raw"), os.path.join(d, "out.raw")
        inputs.tofile(raw_in)
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0", VK_LOADER_LAYERS_DISABLE="~implicit~")
        subprocess.run([ffmpeg, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}",
                        "-framerate", str(src_fps), "-i", raw_in, "-vf", vf, "-fps_mode", "passthrough",
                        "-pix_fmt", "rgb24", "-f", "rawvideo", raw_out], check=True, env=env)
        return np.fromfile(raw_out, np.uint8).reshape(-1, h, w, 3)


def _luma(frames):
    """BT.601 luma as (T,H,W,1) uint8. Luma is linear in RGB, so blending commutes with it: engines that work in YUV
    (svpflow) and in RGB (the baselines) are scored on equal terms, without clipping artefacts of saturated colours."""
    y = frames.astype(np.float64) @ np.array([0.299, 0.587, 0.114])
    return np.clip(np.rint(y), 0, 255).astype(np.uint8)[..., None]


def _roundtrip_nv12(frames):
    """RGB -> NV12 -> RGB once, so that ground truth and every engine share the same chroma resolution."""
    h, w = frames.shape[1:3]
    with tempfile.TemporaryDirectory() as d:
        raw_in, raw_out = os.path.join(d, "in.raw"), os.path.join(d, "out.raw")
        frames.tofile(raw_in)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-framerate", "120",
                        "-i", raw_in, "-vf", "format=nv12", "-pix_fmt", "rgb24", "-f", "rawvideo", raw_out], check=True)
        return np.fromfile(raw_out, np.uint8).reshape(-1, h, w, 3)


def _reconstruct(engine, inputs, step, n_out, src_fps, ffmpeg):
    if engine in ("nearest", "blend"):
        out = []
        for n in range(n_out):
            T = 2 * n
            a = T // step
            b = min(a + 1, len(inputs) - 1)
            f = (T - a * step) / step
            if engine == "nearest":
                out.append(inputs[a] if f < 0.5 else inputs[b])
            else:
                out.append(np.rint((1 - f) * inputs[a] + f * inputs[b]).astype(np.uint8))
        return np.stack(out)
    if engine == "minterpolate":
        return _via_ffmpeg(ffmpeg or "ffmpeg", MINTERPOLATE, inputs, src_fps)
    return _via_ffmpeg(ffmpeg or HOST_FFMPEG, "format=nv12,svpflow=fps=60", inputs, src_fps)


def run(kind, engine, source_fps, size=(320, 180), seconds=2.0, ffmpeg=None):
    if engine not in ENGINES:
        raise ValueError(f"unknown engine {engine}")
    if source_fps not in (24, 30):
        raise ValueError("source_fps must be 24 or 30")
    w, h = size
    master, flow = make_clip(kind, w, h, 120, seconds)
    master = _roundtrip_nv12(master)          # engines run in NV12 (what the decoder delivers): put the ground truth there too
    step = 120 // source_fps
    inputs = master[::step]
    n_out = ((len(inputs) - 1) * step) // 2          # 60 fps frames strictly inside the input span
    out = _reconstruct(engine, inputs, step, n_out, source_fps, ffmpeg)
    if engine != "svpflow":
        out = _roundtrip_nv12(out)        # svpflow converts RGB -> NV12 -> RGB; give the baselines the same conversion loss
    n_eval = min(len(out), n_out)
    out, gt_full = _luma(out), _luma(master[::2])
    idx = [n for n in range(n_eval) if (2 * n) % step != 0]
    gt = gt_full
    ps = [min(psnr(out[n], gt[n]), 100.0) for n in idx]
    ss = [ssim(out[n], gt[n]) for n in idx]
    flow60 = flow[0:-1:2] + flow[1::2][: len(flow[0:-1:2])]     # two master steps; exact for translation, close for slow rotation/zoom
    m = min(n_eval, len(flow60) + 1)
    return {
        "clip": kind, "engine": engine, "source_fps": source_fps,
        "psnr": float(np.mean(ps)), "ssim": float(np.mean(ss)),
        "tc": temporal_consistency(out[:m], flow60[: m - 1]),
        "tc_gt": temporal_consistency(gt[:m], flow60[: m - 1]),
        "epe": None, "frames": len(idx),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clip", choices=KINDS)
    ap.add_argument("--engine", choices=ENGINES)
    ap.add_argument("--source-fps", type=int, choices=(24, 30), default=24)
    ap.add_argument("--ffmpeg")
    ap.add_argument("--sweep", help="write a JSON list of all clips x source rates for the given engines (comma separated) to this file")
    ap.add_argument("--engines", default="nearest,blend,minterpolate")
    a = ap.parse_args()
    if a.sweep:
        res = [run(k, e, s, ffmpeg=a.ffmpeg) for e in a.engines.split(",") for k in KINDS for s in (24, 30)]
        with open(a.sweep, "w") as f:
            json.dump(res, f, indent=1)
        print(f"wrote {len(res)} results to {a.sweep}")
        return 0
    if not (a.clip and a.engine):
        ap.error("--clip and --engine are required (or use --sweep)")
    print(json.dumps(run(a.clip, a.engine, a.source_fps, ffmpeg=a.ffmpeg)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
