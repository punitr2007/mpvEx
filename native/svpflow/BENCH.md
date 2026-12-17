# svpflow benchmarks

All numbers are milliseconds per frame, 1080p, from `native/svpflow/tests/bench_transfer`
(upload into a host-mapped slot, compute copy slot to slot, download), 300 iterations after 20 warm-up.

## Task 5: transfer path (go/no-go: at most 3 ms transfer per output frame)

Reference device: iQOO Neo 10R, Snapdragon 8s Gen 3, Adreno 735, Android 17 (driver build fbaa41a131).

| Format | Memory pref | upload | GPU copy | download | total (p95) |
|---|---|---|---|---|---|
| NV12 | auto (cached+coherent) | 0.59 | 1.10 | 0.62 | 2.31 (3.37) |
| NV12 | coherent only | 0.66 | 1.12 | 0.70 | 2.48 (3.36) |
| NV12 | cached | 0.54 | 1.10 | 0.59 | 2.23 (3.24) |
| P010 | auto | 0.82 | 1.30 | 0.88 | 3.00 (4.42) |

Per output frame at 23.976 to 59.94 (uploads at 24 Hz, downloads at 60 Hz): NV12 about
0.4 x 0.59 + 0.62 = 0.86 ms; P010 about 0.4 x 0.82 + 0.88 = 1.2 ms. **Gate passed: well under 3 ms.**
(The compute copy is only the benchmark's stand-in for GPU work and is not transfer cost.)

On the phone all three memory preferences behave alike: the driver's host-visible memory is
cached and coherent. Not so on desktop, where reading back from non-cached host memory cost
182 ms per frame against 0.19 ms from cached memory (RTX 3050 / RADV, same code). The engine therefore
prefers cached+coherent memory, then cached, then device-local coherent, and `SVPFLOW_XFER`
(`auto|coherent|cached`) overrides it for experiments.

`AHardwareBuffer` import was not built: the staging path already passes the gate, and it would not
remove a copy (decoded frames arrive in mpv-owned memory, not in our buffers). Revisit only if
later measurements (Task 8) show transfer as a bottleneck.
