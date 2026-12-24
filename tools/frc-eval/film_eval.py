#!/usr/bin/env python3
"""Real-footage check: drop every second frame of a clip, rebuild it with svpflow at the midpoint (the 48 fps case), and
compare with the real frame. The synthetic gate cannot show the block tearing that textured film provokes; this can.

  film_eval.py <video> <start seconds> [quality=medium]      (needs tools/svpflow-render/build-render-ffmpeg.sh)
"""
import os, subprocess, sys, tempfile
import numpy as np

RF = os.path.expanduser(os.environ.get("RENDER_FFMPEG", "~/Local_Codebase/Projects/libmpv-build/render-ffmpeg/bin/ffmpeg"))
W, H = 1920, 1080


def blocks(a, k=8):
    return a[:H // k * k].reshape(H // k, k, W // k, k).mean((1, 3))


def score(out, gt):
    d = np.abs(out.astype(np.float32) - gt)
    b = np.sort(blocks(d).ravel())
    return 10 * np.log10(65025 / max(1e-3, (d ** 2).mean())), b[-b.size // 100:].mean()      # PSNR, mean error of the worst 1% of blocks


def main(video, start, quality="medium"):
    raw = ["-f", "rawvideo", "-pix_fmt", "nv12", "-"]
    data = subprocess.run(["ffmpeg", "-v", "error", "-ss", start, "-i", video, "-map", "0:v:0", "-frames:v", "97", "-vf", f"scale={W}:{H}",
                           "-fps_mode", "passthrough", *raw], capture_output=True, check=True).stdout
    f = np.frombuffer(data, np.uint8).reshape(-1, H * 3 // 2, W)
    assert len(f) >= 5, "clip too short"
    with tempfile.TemporaryDirectory() as t:
        half = f"{t}/half.mkv"
        subprocess.run(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "nv12", "-s", f"{W}x{H}", "-r", "12", "-i", "-", "-c:v", "libx264",
                        "-qp", "0", "-preset", "ultrafast", "-pix_fmt", "yuv420p", half], input=f[::2].tobytes(), check=True)
        got = subprocess.run([RF, "-nostdin", "-v", "error", "-i", half, "-vf", f"format=nv12,svpflow=fps=24:quality={quality}",
                              "-fps_mode", "passthrough", "-c:v", "rawvideo", "-f", "nut", f"{t}/out.nut"], check=True)
        o = np.frombuffer(subprocess.run(["ffmpeg", "-v", "error", "-i", f"{t}/out.nut", "-fps_mode", "passthrough", *raw],
                                         capture_output=True, check=True).stdout, np.uint8).reshape(-1, H * 3 // 2, W)
    y = f[:, :H].astype(np.float32)
    idx = [i for i in range(1, len(y) - 1, 2) if np.abs(y[i - 1] - y[i + 1]).mean() < 25]                          # skip scene cuts
    svp = np.mean([score(o[i, :H], y[i]) for i in idx], 0)
    mix = np.mean([score((y[i - 1] + y[i + 1]) / 2, y[i]) for i in idx], 0)
    print(f"{len(idx)} frames | svpflow {svp[0]:.2f} dB, worst 1% error {svp[1]:.1f} | blend {mix[0]:.2f} dB, worst 1% error {mix[1]:.1f}")
    ok = svp[0] > mix[0] and svp[1] < mix[1]
    print("PASS" if ok else "FAIL: svpflow must beat a plain blend on both")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:4]))
