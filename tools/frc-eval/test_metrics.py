import numpy as np
import pytest
from metrics import psnr, ssim, temporal_consistency, epe
from synth_clips import make_clip, KINDS


def test_identical_frames_are_perfect():
    a = np.random.default_rng(0).integers(0, 256, (64, 64, 3), dtype=np.uint8)
    assert psnr(a, a) == float("inf")
    assert abs(ssim(a, a) - 1.0) < 1e-9


def test_psnr_known_value():
    a = np.zeros((16, 16, 3), np.uint8)
    b = np.full((16, 16, 3), 10, np.uint8)
    assert abs(psnr(a, b) - 20 * np.log10(255 / 10)) < 1e-9


def test_ssim_drops_with_noise():
    rng = np.random.default_rng(1)
    ramp = np.tile(np.linspace(40, 200, 64)[None, :, None], (64, 1, 3))
    a = ramp.astype(np.uint8)
    mild = np.clip(ramp + rng.normal(0, 4, ramp.shape), 0, 255).astype(np.uint8)
    heavy = np.clip(ramp + rng.normal(0, 30, ramp.shape), 0, 255).astype(np.uint8)
    assert ssim(a, mild) > ssim(a, heavy)
    assert ssim(a, heavy) < 0.5


def test_epe_unit_difference():
    gt = np.zeros((8, 8, 2), np.float32)
    gt[..., 0] = 1
    est = gt.copy()
    est[..., 0] = 2
    assert abs(epe(est, gt) - 1.0) < 1e-6
    assert epe(gt, gt) == 0.0


def test_epe_ignores_nan_ground_truth():
    gt = np.zeros((8, 8, 2), np.float32)
    gt[0, 0] = np.nan
    est = np.ones((8, 8, 2), np.float32)
    assert abs(epe(est, gt) - np.sqrt(2)) < 1e-6


def test_temporal_consistency_pure_translation_ground_truth():
    frames, flow = make_clip("translate", 128, 96, 120, 0.5)   # integer flow, exact
    assert temporal_consistency(frames, flow) < 1e-3


def test_temporal_consistency_detects_flicker():
    frames, flow = make_clip("translate", 128, 96, 120, 0.5)
    noisy = frames.copy()
    noisy[1::2] = np.clip(noisy[1::2].astype(int) + 40, 0, 255).astype(np.uint8)
    assert temporal_consistency(noisy, flow) > 0.05


@pytest.mark.parametrize("kind", KINDS)
def test_clip_shapes(kind):
    frames, flow = make_clip(kind, 96, 64, 120, 0.25)
    T = frames.shape[0]
    assert frames.shape == (T, 64, 96, 3) and frames.dtype == np.uint8
    assert flow.shape == (T - 1, 64, 96, 2) and flow.dtype == np.float32
    assert T == 30


def test_cut_clip_has_no_flow_at_the_cut():
    frames, flow = make_clip("cut", 96, 64, 120, 0.5)
    mid = frames.shape[0] // 2 - 1
    assert np.isnan(flow[mid]).all()
    assert np.isfinite(flow[0]).all()


def test_clips_are_deterministic():
    a, _ = make_clip("occlude", 96, 64, 120, 0.25)
    b, _ = make_clip("occlude", 96, 64, 120, 0.25)
    assert (a == b).all()


@pytest.mark.parametrize("kind", ["anime_flat", "occlude"])
def test_moving_objects_stay_in_view(kind):
    frames, _ = make_clip(kind, 160, 90, 120, 2.0)
    late = frames[200:]
    differs = [(late[i] != late[i + 5]).any(axis=-1).mean() for i in range(len(late) - 5)]
    assert min(differs) > 0.01      # something still moves late in the clip, between frames 5 apart
