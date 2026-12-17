"""Deterministic synthetic clips with analytic ground-truth flow (dev-only).

make_clip(kind, w, h, fps, seconds) -> (frames [T,H,W,3] uint8, flow [T-1,H,W,2] float32)
flow[t] maps frame t to frame t+1 in pixels (NaN where undefined, e.g. across a cut).
The clip is generated at the given rate, which the evaluation always sets to the 120 fps master.
"""
import numpy as np

KINDS = ["translate", "rotate", "zoom", "occlude", "cut", "fade", "static_logo", "anime_flat"]


def _texture(seed, size=512):
    rng = np.random.default_rng(seed)
    noise = rng.random((size, size, 3))
    f = np.fft.fft2(noise, axes=(0, 1))
    fy = np.fft.fftfreq(size)[:, None]
    fx = np.fft.fftfreq(size)[None, :]
    lp = np.exp(-(fx ** 2 + fy ** 2) / (2 * 0.06 ** 2))[..., None]
    smooth = np.real(np.fft.ifft2(f * lp, axes=(0, 1)))
    smooth = (smooth - smooth.min()) / (smooth.max() - smooth.min())
    hi = rng.random((size, size, 3)) * 0.15
    return np.clip(smooth * 0.85 + hi, 0, 1) * 255.0


def _sample(tex, qx, qy):
    """Bilinear, periodic."""
    th, tw, _ = tex.shape
    x0, y0 = np.floor(qx).astype(int), np.floor(qy).astype(int)
    fx, fy = (qx - x0)[..., None], (qy - y0)[..., None]
    xa, xb, ya, yb = x0 % tw, (x0 + 1) % tw, y0 % th, (y0 + 1) % th
    return (tex[ya, xa] * (1 - fx) * (1 - fy) + tex[ya, xb] * fx * (1 - fy) +
            tex[yb, xa] * (1 - fx) * fy + tex[yb, xb] * fx * fy)


class _Background:
    """q_t(p) = M_t (p - c) + c + b_t ; content seen at pixel p is texture[q_t(p)]."""

    def __init__(self, w, h, d=(0.0, 0.0), rot=0.0, zoom=0.0):
        self.c = np.array([(w - 1) / 2.0, (h - 1) / 2.0])
        self.d, self.rot, self.zoom = np.array(d, float), rot, zoom
        self.ys, self.xs = np.mgrid[0:h, 0:w].astype(np.float64)

    def _m(self, t):
        s, a = 1.0 + self.zoom * t, self.rot * t
        return s * np.array([[np.cos(a), -np.sin(a)], [np.sin(a), np.cos(a)]])

    def q(self, t):
        m = self._m(t)
        px, py = self.xs - self.c[0], self.ys - self.c[1]
        qx = m[0, 0] * px + m[0, 1] * py + self.c[0] - self.d[0] * t
        qy = m[1, 0] * px + m[1, 1] * py + self.c[1] - self.d[1] * t
        return qx, qy

    def flow(self, t):
        qx, qy = self.q(t)
        m1 = np.linalg.inv(self._m(t + 1))
        rx, ry = qx - self.c[0] + self.d[0] * (t + 1), qy - self.c[1] + self.d[1] * (t + 1)
        nx = m1[0, 0] * rx + m1[0, 1] * ry + self.c[0]
        ny = m1[1, 0] * rx + m1[1, 1] * ry + self.c[1]
        return np.stack([nx - self.xs, ny - self.ys], axis=-1).astype(np.float32)


def _wrap(v, lo, hi):
    """Keep a moving object cycling through the frame: leaves on one side, re-enters on the other."""
    return lo + (v - lo) % (hi - lo)


def _rect_mask(xs, ys, x, y, w, h):
    return (xs >= x) & (xs < x + w) & (ys >= y) & (ys < y + h)


def _stripes(xs, ys, x0, y0):
    return (((xs - x0) // 4 + (ys - y0) // 4) % 2).astype(np.float64)


def make_clip(kind, w, h, fps, seconds):
    if kind not in KINDS:
        raise ValueError(kind)
    n = int(round(fps * seconds))
    tex, tex_b = _texture(11), _texture(23)
    bg = {
        "translate": _Background(w, h, d=(2.0, 1.0)),
        "rotate": _Background(w, h, rot=0.004),
        "zoom": _Background(w, h, zoom=0.002),
        "occlude": _Background(w, h, d=(1.0, 0.0)),
        "cut": _Background(w, h, d=(2.0, 1.0)),
        "fade": _Background(w, h, d=(1.0, 1.0)),
        "static_logo": _Background(w, h, d=(2.0, 1.0)),
        "anime_flat": None,
    }[kind]
    frames = np.zeros((n, h, w, 3), np.uint8)
    flow = np.zeros((n - 1, h, w, 2), np.float32)
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float64)

    def render(t):
        img = np.zeros((h, w, 3))
        fl = np.zeros((h, w, 2), np.float32)
        if kind == "anime_flat":
            img[:] = (120, 190, 230)
            img[int(h * 0.7):] = (90, 160, 70)
            fl[:] = 0
            # moving ellipse (6,0) and rectangle (-5,2), flat colours with dark outlines
            ex, ey = _wrap(w * 0.2 + 6 * t, -0.18 * w, 1.18 * w), h * 0.35
            e = ((xs - ex) / (w * 0.18)) ** 2 + ((ys - ey) / (h * 0.28)) ** 2
            img[e <= 1.0] = (240, 200, 40)
            img[(e <= 1.0) & (e > 0.82)] = (20, 20, 20)
            fl[e <= 1.0] = (6, 0)
            rx, ry = _wrap(w * 0.75 - 5 * t, -0.3 * w, w), _wrap(h * 0.3 + 2 * t, -0.4 * h, h)
            r = _rect_mask(xs, ys, rx, ry, w * 0.3, h * 0.4)
            img[r] = (200, 60, 60)
            edge = r & ~_rect_mask(xs, ys, rx + 2, ry + 2, w * 0.3 - 4, h * 0.4 - 4)
            img[edge] = (20, 20, 20)
            fl[r] = (-5, 2)
            return img, fl
        texture = tex_b if (kind == "cut" and t >= n // 2) else tex
        qx, qy = bg.q(t)
        img = _sample(texture, qx, qy)
        fl = bg.flow(t)
        if kind == "fade":
            img = img * (1.0 - 0.7 * t / max(n - 1, 1))
        if kind == "occlude":
            x0, y0 = _wrap(w * 0.15 + 3 * t, -24.0, w), h * 0.3
            m = _rect_mask(xs, ys, x0, y0, 24, 24)
            img[m] = (_stripes(xs, ys, x0, y0)[m][:, None] * 200 + 30) * np.array([1.0, 0.6, 0.3])
            fl[m] = (3, 0)
        if kind == "static_logo":
            m = _rect_mask(xs, ys, 6, 6, 40, 20)
            img[m] = (_stripes(xs, ys, 6, 6)[m][:, None] * 220 + 20)
            fl[m] = (0, 0)
        return img, fl

    for t in range(n):
        img, fl = render(t)
        frames[t] = np.clip(np.rint(img), 0, 255).astype(np.uint8)
        if t < n - 1:
            flow[t] = fl
    if kind == "cut":
        flow[n // 2 - 1] = np.nan
    return frames, flow
