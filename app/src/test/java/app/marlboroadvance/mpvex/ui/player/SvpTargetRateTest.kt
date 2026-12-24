package app.marlboroadvance.mpvex.ui.player

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class SvpTargetRateTest {
  private val panel = listOf(60f, 90f, 120f, 144f)

  @Test fun film_rate_is_doubled_when_the_panel_shows_it_evenly() {
    assertEquals(48000 to 1001, SvpTargetRate.choose(24000, 1001, panel, false))
    assertEquals(48 to 1, SvpTargetRate.choose(24, 1, panel, false))
  }
  @Test fun film_rate_gets_5_to_2_when_no_mode_divides_the_double() {
    assertEquals(60000 to 1001, SvpTargetRate.choose(24000, 1001, listOf(60f, 90f, 120f), false))
    assertEquals(60 to 1, SvpTargetRate.choose(24, 1, listOf(60f), false))
  }
  @Test fun pal_film_rate_keeps_its_ratio() = assertEquals(125 to 2, SvpTargetRate.choose(25, 1, panel, false))
  @Test fun ntsc_thirty_is_doubled() = assertEquals(60000 to 1001, SvpTargetRate.choose(30000, 1001, panel, false))
  @Test fun thirty_is_doubled() = assertEquals(60 to 1, SvpTargetRate.choose(30, 1, panel, false))
  @Test fun fifty_and_sixty_need_no_filter() {
    assertNull(SvpTargetRate.choose(50, 1, panel, false))
    assertNull(SvpTargetRate.choose(60, 1, panel, false))
  }
  @Test fun match_display_uses_triple_when_the_panel_divides_it() =
    assertEquals(72000 to 1001, SvpTargetRate.choose(24000, 1001, panel, true))
  @Test fun match_display_falls_back_when_no_mode_divides_the_triple() =
    assertEquals(60000 to 1001, SvpTargetRate.choose(24000, 1001, listOf(60f, 120f), true))
  @Test fun unknown_or_invalid_source_rate_is_rejected() {
    assertNull(SvpTargetRate.choose(0, 1, panel, false))
    assertNull(SvpTargetRate.choose(24, 0, panel, false))
  }

  @Test fun rationalOf_recovers_ntsc_fractions() {
    assertEquals(24000 to 1001, SvpTargetRate.rationalOf(23.976023976))
    assertEquals(24000 to 1001, SvpTargetRate.rationalOf(23.98))          // as mpv's rounded log output
    assertEquals(30000 to 1001, SvpTargetRate.rationalOf(29.97003))
    assertEquals(60000 to 1001, SvpTargetRate.rationalOf(59.94006))
  }
  @Test fun rationalOf_keeps_integer_and_odd_rates() {
    assertEquals(24 to 1, SvpTargetRate.rationalOf(24.0))
    assertEquals(25 to 1, SvpTargetRate.rationalOf(25.0))
    assertEquals(25 to 2, SvpTargetRate.rationalOf(12.5))
  }
}
