"""Image and motion metrics for the FRC evaluation (dev-only)."""
import numpy as np


def psnr(a, b):
    mse = np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)
    return float("inf") if mse == 0 else float(10 * np.log10(255.0 ** 2 / mse))


def _box(x, k):
    """Mean over k x k windows (valid region), via an integral image."""
    c = np.cumsum(np.cumsum(np.pad(x, ((1, 0), (1, 0))), axis=0), axis=1)
    s = c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]
    return s / (k * k)


def ssim(a, b, k=8):
    """Mean SSIM over channels with a k x k uniform window."""
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    out = []
    for ch in range(a.shape[2]):
        x, y = a[..., ch].astype(np.float64), b[..., ch].astype(np.float64)
        mx, my = _box(x, k), _box(y, k)
        vx, vy = _box(x * x, k) - mx * mx, _box(y * y, k) - my * my
        cxy = _box(x * y, k) - mx * my
        out.append(np.mean(((2 * mx * my + c1) * (2 * cxy + c2)) / ((mx * mx + my * my + c1) * (vx + vy + c2))))
    return float(np.mean(out))


def epe(flow_est, flow_gt):
    """Mean end-point error over pixels where the ground truth is defined."""
    valid = np.isfinite(flow_gt).all(axis=-1)
    d = flow_est.astype(np.float64) - flow_gt.astype(np.float64)
    return float(np.mean(np.sqrt((d[valid] ** 2).sum(axis=-1))))


def _warp_error(f0, f1, flow):
    """Mean |f1(p + flow) - f0(p)| / 255 over pixels whose target lies inside the frame (bilinear)."""
    h, w, _ = f0.shape
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float64)
    tx, ty = xs + flow[..., 0], ys + flow[..., 1]
    valid = np.isfinite(tx) & np.isfinite(ty) & (tx >= 0) & (ty >= 0) & (tx <= w - 1) & (ty <= h - 1)
    tx, ty = np.where(valid, tx, 0), np.where(valid, ty, 0)
    x0, y0 = np.floor(tx).astype(int), np.floor(ty).astype(int)
    x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
    fx, fy = (tx - x0)[..., None], (ty - y0)[..., None]
    g = f1.astype(np.float64)
    s = (g[y0, x0] * (1 - fx) * (1 - fy) + g[y0, x1] * fx * (1 - fy) +
         g[y1, x0] * (1 - fx) * fy + g[y1, x1] * fx * fy)
    if not valid.any():
        return 0.0
    return float(np.mean(np.abs(s - f0.astype(np.float64))[valid]) / 255.0)


def temporal_consistency(frames, flow):
    """Flicker score: how well consecutive frames agree once the ground-truth motion is undone.
    0 is perfect. flow[t] maps frame t to frame t+1."""
    errs = [_warp_error(frames[t], frames[t + 1], flow[t]) for t in range(len(frames) - 1)
            if np.isfinite(flow[t]).all()]
    return float(np.mean(errs)) if errs else 0.0
