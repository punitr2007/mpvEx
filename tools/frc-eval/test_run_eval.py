import pytest
from run_eval import run


def test_nearest_and_blend_report_all_metrics():
    n = run("translate", "nearest", 24, size=(96, 64), seconds=1.0)
    b = run("translate", "blend", 24, size=(96, 64), seconds=1.0)
    for r in (n, b):
        assert set(r) >= {"clip", "engine", "source_fps", "psnr", "ssim", "tc", "tc_gt", "epe", "frames"}
        assert 0 < r["ssim"] <= 1 and r["psnr"] > 5 and r["frames"] > 0
        assert r["epe"] is None                    # baselines have no vectors
    assert n["psnr"] != b["psnr"]
    assert n["tc_gt"] < 1e-3                       # the reference itself is consistent with its own flow


def test_only_synthesized_frames_are_scored():
    r24 = run("translate", "nearest", 24, size=(96, 64), seconds=1.0)
    r30 = run("translate", "nearest", 30, size=(96, 64), seconds=1.0)
    # 60 fps ground truth frames that coincide with an input frame are excluded
    assert r24["frames"] < 60 and r30["frames"] < 60


def test_unknown_engine_is_rejected():
    with pytest.raises(ValueError):
        run("translate", "magic", 24, size=(96, 64), seconds=0.5)
