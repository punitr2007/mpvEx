package app.marlboroadvance.mpvex.ui.player

/**
 * Decides when the svpflow filter must be removed because the device cannot keep up.
 *
 * mpv hides lateness by dropping frames, so playback speed can read 1.00x while the picture stutters; the signal is
 * the share of output frames that were delayed or dropped over a sliding window. All counters are cumulative, as mpv
 * reports them. Counters going backwards (a seek restarts them) clear the window.
 */
class SvpFlowFallback(private val windowMs: Long = 5000, private val maxBadShare: Double = 0.05) {
  private class Sample(val timeMs: Long, val frames: Long, val bad: Long)

  private val window = ArrayDeque<Sample>()

  /** @return true when the filter should be removed. */
  fun onSample(timeMs: Long, outputFrames: Long, delayed: Long, dropped: Long): Boolean {
    val bad = delayed + dropped
    val last = window.lastOrNull()
    if (last != null && (outputFrames < last.frames || bad < last.bad || timeMs <= last.timeMs)) window.clear()
    window.addLast(Sample(timeMs, outputFrames, bad))
    while (window.size > 2 && timeMs - window[1].timeMs >= windowMs) window.removeFirst()
    val first = window.first()
    if (timeMs - first.timeMs < windowMs) return false
    val frames = outputFrames - first.frames
    return frames >= MIN_FRAMES && (bad - first.bad).toDouble() / frames > maxBadShare
  }

  fun reset() = window.clear()

  private companion object {
    const val MIN_FRAMES = 30L
  }
}
