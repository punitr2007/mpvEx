package app.marlboroadvance.mpvex.preferences

import app.marlboroadvance.mpvex.preferences.preference.PreferenceStore
import app.marlboroadvance.mpvex.preferences.preference.getEnum

enum class TscaleAlgorithm(val mpvValue: String, val displayName: String, val description: String) {
  OVERSAMPLE("oversample", "Oversample (Default)", "Low GPU cost, minimizes judder and ghosting"),
  MITCHELL("mitchell", "Mitchell-Netravali", "Balanced cubic filter, smooth motion with mild blur"),
  SPLINE("spline36", "Spline36", "High-order spline, preserves edge sharpness during pans"),
  BICUBIC("bicubic", "Bicubic", "Standard bicubic interpolation"),
  TRIANGLE("triangle", "Triangle (Bilinear)", "Linear temporal cross-fade between frames"),
  BOX("box", "Box (Nearest)", "Nearest-neighbor step temporal sampling")
}

enum class MotionTargetMode(val displayName: String) {
  MATCH_DISPLAY("Match Screen Refresh Rate (Auto 144Hz/120Hz/60Hz)"),
  DOUBLE_FPS("2x Frame Rate (48fps / 60fps)"),
}

enum class SvpQuality(val displayName: String, val filterName: String) {
  LOW("Low (fastest)", "low"),
  MEDIUM("Medium", "medium"),
  HIGH("High", "high"),
}

enum class MotionMethod(val displayName: String, val description: String) {
  SVPFLOW("Smooth Motion (GPU, before rendering)", "Motion-compensated frame rate conversion on decoded frames; subtitles and OSD stay sharp. Needs Vulkan."),
  VULKAN_FRC("Clean-Room Vulkan FRC (Real-Time 60/120fps)", "In-swapchain Vulkan compute frame doubling & tripling via zero-copy GPU pipeline"),
  DISPLAY_RESAMPLE("Display Vsync Resampling (Match Refresh Rate)", "GPU temporal reconstruction synced to physical screen refresh rate"),
  FILTER_MCI("Motion-Compensated Interpolation (MCI 60fps)", "Synthesizes intermediate frames with motion vectors (High CPU)"),
  FILTER_BLEND("Temporal Blend Interpolator (60fps)", "Linear cross-frame temporal blend filter (Medium CPU)"),
  LSFG_FRAMEGEN("LSFG Frame Generation (Lossless Scaling)", "Native Vulkan frame generation via liblsfg-android.so — lightweight, real-time 2×–4× FPS boost"),
}

class MotionPreferences(
  preferenceStore: PreferenceStore,
) {
  val enableMotionSmoothing = preferenceStore.getBoolean("motion_smoothing_enabled", false)
  val motionMethod = preferenceStore.getEnum("motion_method", MotionMethod.DISPLAY_RESAMPLE)
  val svpQuality = preferenceStore.getEnum("motion_svp_quality", SvpQuality.MEDIUM)
  val svpMatchDisplay = preferenceStore.getBoolean("motion_svp_match_display", false)
  val tscaleAlgorithm = preferenceStore.getEnum("motion_tscale_algorithm", TscaleAlgorithm.MITCHELL)
  val motionTargetMode = preferenceStore.getEnum("motion_target_mode", MotionTargetMode.MATCH_DISPLAY)
  
  // FSR Sharpening Preferences
  val enableFSR = preferenceStore.getBoolean("motion_fsr_enabled", false)
  val fsrSharpness = preferenceStore.getFloat("motion_fsr_sharpness", 0.5f)

  // RIFE Model & Neural Interpolation Settings
  val selectedRifeModel = preferenceStore.getString("motion_rife_selected_model", "rife-v4.13-lite")
  val rifeFastMode = preferenceStore.getBoolean("motion_rife_fast_mode", true)
  val rifeTiling = preferenceStore.getBoolean("motion_rife_tiling", false)

  // Safety & VFR Guard
  val protectVFR = preferenceStore.getBoolean("motion_protect_vfr", true)
}
