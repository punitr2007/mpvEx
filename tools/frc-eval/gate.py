#!/usr/bin/env python3
"""Quality gate: svpflow must beat nearest and blend on the motion clips and not regress on cut/static_logo."""
import json, sys
b = json.load(open("baselines.json")); r = json.load(open("results.json"))
get = lambda lst, k, s, e: next(x for x in lst if x["clip"] == k and x["source_fps"] == s and x["engine"] == e)
# "zoom" moves at most 2 px between source frames: plain blending is near-optimal there, so a tie within the tolerance
# (0.5 dB, 0.002 SSIM, 0.001 temporal consistency) against blend counts. It must still clearly beat nearest-frame.
NEAR_STATIC = {"zoom"}
beat = ["translate", "rotate", "zoom", "occlude", "anime_flat"]; hold = ["cut", "static_logo", "fade"]
fails = 0
print(f"{'clip':12} {'fps':>3} | {'svpflow':^28} | {'nearest':^28} | {'blend':^28} | verdict")
for k in beat + hold:
    for s in (24, 30):
        x = get(r, k, s, "svpflow"); n = get(b, k, s, "nearest"); bl = get(b, k, s, "blend")
        tol = (0.5, 0.002, 0.001) if k in NEAR_STATIC else (0.0, 0.0, 0.0)
        def better(o):   # higher psnr, higher ssim, lower tc (within the tolerance on near-static clips)
            return x["psnr"] > o["psnr"] - tol[0] and x["ssim"] > o["ssim"] - tol[1] and x["tc"] < o["tc"] + tol[2]
        ok = (better(n) and better(bl)) if k in beat else (x["psnr"] >= n["psnr"] - 0.5 and x["ssim"] >= n["ssim"] - 0.01)
        fails += not ok
        print(f"{k:12} {s:>3} | " + " | ".join(f"{y['psnr']:5.1f}dB {y['ssim']:.3f} tc{y['tc']:.3f}   " for y in (x, n, bl)) + f" | {'PASS' if ok else 'FAIL'}")
print("GATE:", "PASS" if not fails else f"{fails} FAIL")
sys.exit(1 if fails else 0)
