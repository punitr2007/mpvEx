package app.marlboroadvance.mpvex.ui.player

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SvpFlowFallbackTest {
  /** One sample per second at 60 output frames per second; `badPerSec` frames delayed or dropped each second. */
  private fun feed(f: SvpFlowFallback, seconds: Int, badPerSec: Double, start: Int = 0, framesBase: Long = 0, badBase: Long = 0): List<Boolean> =
    (start..start + seconds).map { s ->
      val k = s - start
      f.onSample(s * 1000L, framesBase + 60L * k, (badBase + Math.round(badPerSec * k)) / 2, (badBase + Math.round(badPerSec * k)) - (badBase + Math.round(badPerSec * k)) / 2)
    }

  @Test fun stays_off_when_healthy() = assertFalse(feed(SvpFlowFallback(), 10, 0.0).any { it })

  @Test fun trips_above_5_percent() {
    val r = feed(SvpFlowFallback(), 6, 3.6)      // 6% of 60 fps
    assertFalse("must not trip before the window is full", r.take(5).any { it })
    assertTrue(r[5])
  }

  @Test fun stays_off_at_or_below_5_percent() = assertFalse(feed(SvpFlowFallback(), 10, 2.9).any { it })

  @Test fun ignores_short_burst() {
    val f = SvpFlowFallback()
    val out = (0..8).map { s -> f.onSample(s * 1000L, 60L * s, if (s >= 3) 10 else 0, 0) }   // 10 frames late once, then healthy
    assertFalse(out.any { it })
  }

  @Test fun resets_after_seek() {
    val f = SvpFlowFallback()
    feed(f, 4, 6.0)                                                    // 10% bad for four seconds: not yet judged
    assertFalse(f.onSample(5000, 5, 0, 0))                             // counters went backwards (a seek): window cleared
    assertFalse(f.onSample(6000, 65, 0, 0))                            // healthy afterwards
    assertFalse(f.onSample(10000, 305, 0, 0))
  }
}
