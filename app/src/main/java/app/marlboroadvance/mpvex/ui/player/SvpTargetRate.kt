package app.marlboroadvance.mpvex.ui.player

import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Output rate for the svpflow filter, as an exact fraction (spec 7.9).
 *
 * Film rates (up to 26 fps) get 2.5x, an exact 5:2 cadence (23.976 gives 59.94); 30 fps gets 2x; anything faster
 * needs no filter. With [matchDisplay], a film rate gets 3x when a display mode is a whole multiple of that rate
 * (144 Hz for 23.976 gives 71.93 fps), so every refresh shows one output frame.
 */
object SvpTargetRate {
  private const val FILM_MAX = 26.0
  private const val THIRTY_MAX = 31.0

  fun choose(sourceNum: Int, sourceDen: Int, displayModesHz: List<Float>, matchDisplay: Boolean): Pair<Int, Int>? {
    if (sourceNum <= 0 || sourceDen <= 0) return null
    val src = sourceNum.toDouble() / sourceDen
    return when {
      src > THIRTY_MAX -> null
      src <= FILM_MAX -> if (matchDisplay && panelDividesTriple(src, displayModesHz)) reduce(sourceNum * 3L, sourceDen.toLong())
      else reduce(sourceNum * 5L, sourceDen * 2L)
      else -> reduce(sourceNum * 2L, sourceDen.toLong())
    }
  }

  /** Exact fraction for a frame rate that mpv reports as a double (NTSC rates are n/1001). */
  fun rationalOf(fps: Double): Pair<Int, Int> {
    for (n in intArrayOf(24000, 30000, 48000, 60000, 120000)) if (abs(fps - n / 1001.0) < 0.01) return n to 1001
    val whole = fps.roundToInt()
    if (abs(fps - whole) < 0.01) return whole to 1
    return reduce((fps * 1000).roundToInt().toLong(), 1000L)
  }

  private fun panelDividesTriple(src: Double, modes: List<Float>): Boolean {
    val out = src * 3
    return modes.any { hz ->
      val ratio = hz / out
      ratio >= 0.99 && abs(ratio - ratio.roundToInt()) < 0.01
    }
  }

  private fun reduce(n: Long, d: Long): Pair<Int, Int> {
    var a = n
    var b = d
    while (b != 0L) { val t = a % b; a = b; b = t }
    return (n / a).toInt() to (d / a).toInt()
  }
}
