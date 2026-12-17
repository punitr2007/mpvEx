package app.marlboroadvance.mpvex.domain.motion

import android.content.Context
import android.util.Log
import app.marlboroadvance.mpvex.domain.frc.FrcSession
import app.marlboroadvance.mpvex.domain.lsfg.LsfgSession
import app.marlboroadvance.mpvex.domain.lsfg.NativeLsfgEngine
import app.marlboroadvance.mpvex.preferences.DecoderPreferences
import app.marlboroadvance.mpvex.preferences.LsfgPreferences
import app.marlboroadvance.mpvex.preferences.MotionMethod
import app.marlboroadvance.mpvex.preferences.MotionPreferences
import app.marlboroadvance.mpvex.preferences.MotionTargetMode
import `is`.xyz.mpv.MPVLib
import java.io.File
import java.io.FileOutputStream

class MotionManager(
  private val context: Context,
  private val motionPreferences: MotionPreferences,
  private val decoderPreferences: DecoderPreferences,
  private val lsfgPreferences: LsfgPreferences,
) {
  companion object {
    private const val TAG = "MotionManager"
    private const val SHADER_DIR = "shaders/motion"
    const val FSR_SHADER_FILE = "FSR_RCAS.glsl"
  }

  private var shaderDir: File? = null
  private var isInitialized = false

  /** LsfgSession is created lazily when LSFG_FRAMEGEN is selected */
  var lsfgSession: LsfgSession? = null
    private set

  /** FrcSession is created lazily when VULKAN_FRC is selected */
  var frcSession: FrcSession? = null
    private set

  fun getOrCreateFrcSession(): FrcSession {
    return frcSession ?: FrcSession(context).also { frcSession = it }
  }

  var onFrcSessionStopped: (() -> Unit)? = null

  fun stopFrcSession() {
    frcSession?.stop()
    frcSession = null
    onFrcSessionStopped?.invoke()
  }

  // ── Shader initialisation (GLSL for display-resample / FSR) ──────────────

  fun initialize(): Boolean {
    if (isInitialized) return true

    return try {
      shaderDir = File(context.filesDir, SHADER_DIR)
      if (!shaderDir!!.exists()) shaderDir!!.mkdirs()

      val assetList = context.assets.list(SHADER_DIR) ?: emptyArray()
      for (file in assetList) {
        if (file.endsWith(".glsl")) copyShaderFromAssets(file)
      }

      isInitialized = true
      true
    } catch (e: Exception) {
      Log.e(TAG, "Failed to initialize MotionManager shaders", e)
      isInitialized = false
      false
    }
  }

  private fun copyShaderFromAssets(fileName: String): Boolean {
    val destFile = File(shaderDir, fileName)
    if (destFile.exists() && destFile.length() > 0) return false

    return try {
      context.assets.open("$SHADER_DIR/$fileName").use { input ->
        FileOutputStream(destFile).use { output -> input.copyTo(output) }
      }
      true
    } catch (e: Exception) {
      Log.e(TAG, "Error copying shader $fileName", e)
      false
    }
  }

  fun getShaderPath(fileName: String): String? {
    if (!initialize()) return null
    val file = File(shaderDir, fileName)
    return if (file.exists()) file.absolutePath else null
  }

  // ── LSFG session management ───────────────────────────────────────────────

  /** Call once from PlayerActivity.onCreate to pre-load the LSFG engine. */
  fun initLsfgEngine() {
    if (!NativeLsfgEngine.isBridgeAvailable()) {
      Log.e(TAG, "LSFG bridge not available — libmpvex_lsfg.so failed to load")
      return
    }
    NativeLsfgEngine.load()
  }

  /**
   * Get or create the LsfgSession. Called before startContext().
   * Injection-friendly: returns the session so the caller (PlayerActivity)
   * can wire it to the mpv render callback.
   */
  fun getOrCreateLsfgSession(): LsfgSession {
    return lsfgSession ?: LsfgSession(context, lsfgPreferences).also { lsfgSession = it }
  }

  var onLsfgSessionStopped: (() -> Unit)? = null

  fun stopLsfgSession() {
    lsfgSession?.stop()
    lsfgSession = null
    onLsfgSessionStopped?.invoke()
  }

  // ── applyOptions: main mpv property setter ───────────────────────────────

  /**
   * Apply motion smoothing options to the running mpv instance.
   *
   * @param isInitTime       true during MPV initOptions (setOptionString),
   *                         false during live playback (setPropertyString).
   * @param displayRefreshRate active display refresh rate in Hz.
   * @param isVFR            true if source video has variable framerate.
   */
  fun applyOptions(
    isInitTime: Boolean,
    displayRefreshRate: Float = 60f,
    isVFR: Boolean = false,
  ) {
    val motionEnabled = motionPreferences.enableMotionSmoothing.get()
    val fsrEnabled    = motionPreferences.enableFSR.get()
    val protectVfr    = motionPreferences.protectVFR.get()
    val method        = motionPreferences.motionMethod.get()

    val shouldSmooth = motionEnabled && (!isVFR || !protectVfr)

    val setter: (String, String) -> Unit = { key, value ->
      if (isInitTime) MPVLib.setOptionString(key, value)
      else            MPVLib.setPropertyString(key, value)
    }

    if (shouldSmooth) {
      when (method) {

        // ── Clean-Room Vulkan Compute Frame Interpolation (FRC) ─────────────
        MotionMethod.VULKAN_FRC -> {
          setter("hwdec", "mediacodec-copy,mediacodec,no")
          setter("audio-pitch-correction", "yes")
          setter("video-sync", "audio")
          setter("interpolation", "no")
          setter("display-fps-override", "0")
          setter("override-display-fps", "0")
          setter("target-colorspace-hint", "no")
          setter("target-prim", "bt.709")
          setter("target-trc", "bt.1886")
          setter("fbo-format", "rgba8")
          setter("dither-depth", "8")

          if (!isInitTime) {
            runCatching { MPVLib.command("vf", "remove", "@motion") }
            runCatching {
              MPVLib.command(
                "show-text",
                "Clean-Room Vulkan FRC: 2×/Display Match (Adreno 735)",
                "2500"
              )
            }
          }
        }

        // ── svpflow — motion-compensated conversion in mpv's filter chain, before rendering ──
        // The filter itself is added per file by MPVView.applySvpFlow() once the source frame rate is known.
        MotionMethod.SVPFLOW -> {
          setter("hwdec", "mediacodec-copy,mediacodec,no")      // the filter needs frames in system memory
          setter("audio-pitch-correction", "yes")
          setter("video-sync", "audio")
          setter("interpolation", "no")                         // mpv must not interpolate the converted stream again
          setter("display-fps-override", "0")
          setter("override-display-fps", "0")
          if (!isInitTime) runCatching { MPVLib.command("vf", "remove", "@motion") }
        }

        // ── LSFG — Native Vulkan frame generation ───────────────────────────
        MotionMethod.LSFG_FRAMEGEN -> {
          // mpv must use audio-sync so it doesn't fight display timing.
          // hwdec=mediacodec-copy keeps decoded frames accessible as AHardwareBuffers.
          // interpolation=no — LSFG handles ALL frame generation natively.
          setter("hwdec", "mediacodec-copy,mediacodec,no")
          setter("audio-pitch-correction", "yes")
          setter("video-sync", "audio")
          setter("interpolation", "no")
          setter("display-fps-override", "0")
          setter("override-display-fps", "0")

          // ImageReader only supports standard RGBA_8888 (format 1).
          // Force mpv to tone-map HDR to SDR Rec.709 so frames match ImageReader format
          // and prevent Android ImageReader from dropping frames with format 0x2b mismatch.
          setter("target-colorspace-hint", "no")
          setter("target-prim", "bt.709")
          setter("target-trc", "bt.1886")
          setter("fbo-format", "rgba8")
          setter("dither-depth", "8")

          if (!isInitTime) {
            runCatching { MPVLib.command("vf", "remove", "@motion") }
            val mult = lsfgPreferences.multiplier.get()
            val flow = lsfgPreferences.flowScale.get()
            runCatching {
              MPVLib.command(
                "show-text",
                "LSFG Frame Generation: ${mult}× (flow=${flow}) — Vulkan Adreno 735",
                "2500"
              )
            }
          }
        }

        // ── mpv display-resample ─────────────────────────────────────────────
        MotionMethod.DISPLAY_RESAMPLE -> {
          setter("target-colorspace-hint", "yes")
          setter("target-prim", "auto")
          setter("target-trc", "auto")
          setter("fbo-format", "auto")
          setter("dither-depth", "auto")
          setter("hwdec", "mediacodec-copy,mediacodec,no")
          setter("audio-pitch-correction", "yes")
          setter("video-sync-max-video-change", "5")
          if (!isInitTime) runCatching { MPVLib.command("vf", "remove", "@motion") }
          setter("video-sync", "display-resample")
          setter("interpolation", "yes")

          val algorithm = motionPreferences.tscaleAlgorithm.get()
          setter("tscale", algorithm.mpvValue)
          setter("tscale-blur", "0.95")
          setter("tscale-clamp", "0.0")

          val roundedHz = displayRefreshRate.toInt().coerceIn(48, 240)
          val modeStr = when (motionPreferences.motionTargetMode.get()) {
            MotionTargetMode.MATCH_DISPLAY -> {
              setter("display-fps-override", roundedHz.toString())
              setter("override-display-fps", roundedHz.toString())
              "${roundedHz}Hz Display Match"
            }
            MotionTargetMode.DOUBLE_FPS    -> {
              setter("display-fps-override", "60")
              setter("override-display-fps", "60")
              "60fps Double FPS"
            }
          }
          if (!isInitTime) runCatching { MPVLib.command("show-text", "Motion Smoothing: $modeStr (${algorithm.displayName.substringBefore(" ")})", "2500") }
        }

        // ── MCI ─────────────────────────────────────────────────────────────
        MotionMethod.FILTER_MCI -> {
          setter("video-sync", "audio")
          setter("interpolation", "no")
          setter("override-display-fps", "0")
          val filterStr = "@motion:minterpolate=fps=60:mi_mode=mci:mc_mode=aobmc:me_mode=bidir"
          if (isInitTime) MPVLib.setOptionString("vf-add", filterStr)
          else {
            runCatching { MPVLib.command("vf", "remove", "@motion") }
            MPVLib.command("vf", "add", filterStr)
            runCatching { MPVLib.command("show-text", "Motion Smoothing: MCI 60fps Motion Interpolation Filter", "2500") }
          }
        }

        // ── Blend ────────────────────────────────────────────────────────────
        MotionMethod.FILTER_BLEND -> {
          setter("video-sync", "audio")
          setter("interpolation", "no")
          setter("override-display-fps", "0")
          val filterStr = "@motion:minterpolate=fps=60:mi_mode=blend"
          if (isInitTime) MPVLib.setOptionString("vf-add", filterStr)
          else {
            runCatching { MPVLib.command("vf", "remove", "@motion") }
            MPVLib.command("vf", "add", filterStr)
            runCatching { MPVLib.command("show-text", "Motion Smoothing: Blend 60fps Filter", "2500") }
          }
        }
      }
    } else {
      if (!isInitTime) {
        val defaultHwdec = if (decoderPreferences.tryHWDecoding.get()) "mediacodec,mediacodec-copy,no" else "no"
        setter("hwdec", defaultHwdec)
        runCatching { MPVLib.command("vf", "remove", "@motion") }
        setter("interpolation", "no")
        setter("video-sync", "audio")
        setter("display-fps-override", "0")
        setter("override-display-fps", "0")
        setter("target-colorspace-hint", "yes")
        // Stop LSFG or FRC if running
        if (lsfgSession?.isActive?.value == true) stopLsfgSession()
        if (frcSession?.isActive?.value == true) stopFrcSession()
        runCatching { MPVLib.command("show-text", "Motion Smoothing: OFF (Native 24fps)", "2500") }
      }
    }

    // FSR RCAS Sharpening (independent of motion method)
    if (fsrEnabled) {
      val fsrPath = getShaderPath(FSR_SHADER_FILE)
      if (fsrPath != null) {
        if (isInitTime) MPVLib.setOptionString("glsl-shaders-append", fsrPath)
        else {
          MPVLib.command("change-list", "glsl-shaders", "append", fsrPath)
          val sharpnessPct = (motionPreferences.fsrSharpness.get() * 100).toInt()
          runCatching { MPVLib.command("show-text", "AMD FSR RCAS: $sharpnessPct% Sharpness", "2000") }
        }
      }
    } else if (!isInitTime) {
      val fsrPath = getShaderPath(FSR_SHADER_FILE)
      if (fsrPath != null) MPVLib.command("change-list", "glsl-shaders", "remove", fsrPath)
    }
  }
}
