package app.marlboroadvance.mpvex.ui.player

import android.content.Context
import android.os.Environment
import android.util.AttributeSet

import android.view.KeyCharacterMap
import android.view.KeyEvent
import app.marlboroadvance.mpvex.preferences.AdvancedPreferences
import app.marlboroadvance.mpvex.preferences.AudioPreferences
import app.marlboroadvance.mpvex.preferences.DecoderPreferences
import app.marlboroadvance.mpvex.preferences.MotionPreferences
import app.marlboroadvance.mpvex.preferences.LsfgPreferences
import app.marlboroadvance.mpvex.domain.lsfg.NativeLsfgEngine
import app.marlboroadvance.mpvex.preferences.PlayerPreferences
import app.marlboroadvance.mpvex.preferences.SubtitlesPreferences
import app.marlboroadvance.mpvex.domain.anime4k.Anime4KManager
import app.marlboroadvance.mpvex.domain.motion.MotionManager
import app.marlboroadvance.mpvex.ui.player.PlayerActivity.Companion.TAG
import app.marlboroadvance.mpvex.ui.player.controls.components.panels.toColorHexString
import `is`.xyz.mpv.BaseMPVView
import `is`.xyz.mpv.KeyMapping
import `is`.xyz.mpv.MPVLib
import org.koin.core.component.KoinComponent
import org.koin.core.component.inject
import kotlin.reflect.KProperty

import android.os.Build
import android.view.Surface
import android.view.SurfaceHolder
import android.util.Log
import app.marlboroadvance.mpvex.preferences.MotionTargetMode
import app.marlboroadvance.mpvex.preferences.MotionMethod
import app.marlboroadvance.mpvex.ui.preferences.VulkanUtils

class MPVView(
  context: Context,
  attributes: AttributeSet,
) : BaseMPVView(context, attributes),
  KoinComponent {
  private val audioPreferences: AudioPreferences by inject()
  private val playerPreferences: PlayerPreferences by inject()
  private val decoderPreferences: DecoderPreferences by inject()
  private val motionPreferences: MotionPreferences by inject()
  private val advancedPreferences: AdvancedPreferences by inject()
  private val subtitlesPreferences: SubtitlesPreferences by inject()
  private val anime4kManager: Anime4KManager by inject()
  private val motionManager: MotionManager by inject()
  private val lsfgPreferences: LsfgPreferences by inject()

  var isExiting = false
  var currentFilePath: String? = null
  var targetVideoWidth: Int = 1920
  var targetVideoHeight: Int = 1080

  fun play(path: String) {
    currentFilePath = path
    val isFrc = motionPreferences.enableMotionSmoothing.get() &&
        motionPreferences.motionMethod.get() == MotionMethod.VULKAN_FRC
    if (isFrc) {
      val dm = resources.displayMetrics
      val w = dm.widthPixels
      val h = dm.heightPixels
      targetVideoWidth = w
      targetVideoHeight = h
      Log.i(TAG, "play: Initializing FRC at display resolution ${w}x${h}")
      val session = motionManager.getOrCreateFrcSession()
      val inputSurface = session.prepareInputSurface(w, h)
      MPVLib.attachSurface(inputSurface)
      MPVLib.setPropertyString("force-window", "yes")
      holder.surface?.let {
        if (it.isValid) {
          session.startContext(it, w, h, 2)
          Log.i(TAG, "play: Dispatching loadfile for FRC: $path")
          MPVLib.command("loadfile", path)
        }
      }
    } else {
      playFile(path)
    }
  }

  override fun surfaceCreated(holder: SurfaceHolder) {
    applySurfaceFrameRate(holder)
    val isFrc = motionPreferences.enableMotionSmoothing.get() &&
        motionPreferences.motionMethod.get() == MotionMethod.VULKAN_FRC
    if (isFrc) {
      Log.i(TAG, "surfaceCreated: Intercepting for Vulkan FRC")
      val session = motionManager.getOrCreateFrcSession()
      val bounds = holder.surfaceFrame
      val w = if (bounds.width() > 0) bounds.width() else targetVideoWidth
      val h = if (bounds.height() > 0) bounds.height() else targetVideoHeight
      targetVideoWidth = w
      targetVideoHeight = h
      val inputSurface = session.prepareInputSurface(w, h)
      MPVLib.attachSurface(inputSurface)
      MPVLib.setPropertyString("force-window", "yes")
      holder.surface?.let {
        if (it.isValid) {
          session.startContext(it, w, h, 2)
          currentFilePath?.let { filePath ->
            Log.i(TAG, "surfaceCreated: Dispatching loadfile for FRC: $filePath")
            MPVLib.command("loadfile", filePath)
          }
        }
      }
    } else {
      super.surfaceCreated(holder)
    }
  }

  override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
    super.surfaceChanged(holder, format, width, height)
    applySurfaceFrameRate(holder)
    if (lsfgPreferences.enableLsfg.get() &&
        motionManager.lsfgSession?.isActive?.value == true) {
      holder.surface?.let { motionManager.lsfgSession?.updateOutputSurface(it, width, height) }
    }
    if (motionPreferences.enableMotionSmoothing.get() &&
        motionPreferences.motionMethod.get() == MotionMethod.VULKAN_FRC &&
        motionManager.frcSession?.isActive?.value == true) {
      holder.surface?.let { motionManager.frcSession?.updateOutputSurface(it, width, height) }
    }
  }

  override fun surfaceDestroyed(holder: SurfaceHolder) {
    if (motionManager.lsfgSession?.isActive?.value == true) {
      motionManager.stopLsfgSession()
    }
    if (motionManager.frcSession?.isActive?.value == true) {
      motionManager.stopFrcSession()
    }
    super.surfaceDestroyed(holder)
  }

  /**
   * Safely switches mpv's render target surface dynamically during playback.
   */
  fun switchSurface(newSurface: Surface) {
    if (isExiting || !newSurface.isValid) return
    runCatching {
      MPVLib.attachSurface(newSurface)
      MPVLib.setPropertyString("force-window", "yes")
      Log.i(TAG, "Switched mpv surface to: $newSurface")
    }.onFailure {
      Log.e(TAG, "Failed to switch mpv surface", it)
    }
  }

  /**
   * Directly sets the hardware display refresh rate on the Surface (Android 11+ / API 30+).
   * Prevents Android SurfaceFlinger from dropping refresh rate to 24/60Hz during video playback.
   */
  fun applySurfaceFrameRate(surfaceHolder: SurfaceHolder? = holder, explicitFps: Float? = null) {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      runCatching {
        val surface = surfaceHolder?.surface ?: return
        if (!surface.isValid) return

        val activeDisplay = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) context.display else null
        val maxPanelFps = activeDisplay?.supportedModes?.maxByOrNull { it.refreshRate }?.refreshRate ?: 60f

        val motionEnabled = motionPreferences.enableMotionSmoothing.get()
        val targetFps = explicitFps ?: if (motionEnabled) {
          when (motionPreferences.motionTargetMode.get()) {
            MotionTargetMode.MATCH_DISPLAY -> maxPanelFps
            MotionTargetMode.DOUBLE_FPS -> 60f
          }
        } else {
          0f // 0f resets surface frame rate to system default when motion smoothing is off
        }

        if (targetFps > 0f) {
          if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            surface.setFrameRate(targetFps, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT, Surface.CHANGE_FRAME_RATE_ALWAYS)
          } else {
            surface.setFrameRate(targetFps, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
          }
          Log.d(TAG, "Applied Surface.setFrameRate: $targetFps Hz (Max panel: $maxPanelFps Hz)")
        } else {
          if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            surface.clearFrameRate()
          } else {
            surface.setFrameRate(0f, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
          }
          Log.d(TAG, "Cleared Surface.setFrameRate (motion smoothing disabled)")
        }
      }.onFailure {
        Log.w(TAG, "Failed to apply surface frame rate", it)
      }
    }
  }

  fun getVideoOutAspect(): Double? {
    // Try to get aspect from video-params/aspect first
    val rawAspect = MPVLib.getPropertyDouble("video-params/aspect")
    val rotate = MPVLib.getPropertyInt("video-params/rotate") ?: 0

    // If aspect is not available or 0, calculate from width and height
    val finalAspect = if (rawAspect == null || rawAspect < 0.001) {
      val width = runCatching {
        MPVLib.getPropertyInt("width") ?: MPVLib.getPropertyInt("video-params/w") ?: 0
      }.getOrDefault(0)

      val height = runCatching {
        MPVLib.getPropertyInt("height") ?: MPVLib.getPropertyInt("video-params/h") ?: 0
      }.getOrDefault(0)

      if (width > 0 && height > 0) {
        width.toDouble() / height.toDouble()
      } else {
        null
      }
    } else {
      rawAspect
    }

    return finalAspect?.let { aspect ->
      if (aspect <= 0.001) {
        return null
      }
      val isRotated = (rotate % 180 == 90)
      val correctedAspect = if (isRotated) 1.0 / aspect else aspect
      correctedAspect
    }
  }

  class TrackDelegate(
    private val name: String,
  ) {
    operator fun getValue(
      thisRef: Any?,
      property: KProperty<*>,
    ): Int {
      val v = MPVLib.getPropertyString(name)
      // we can get null here for "no" or other invalid value
      return v?.toIntOrNull() ?: -1
    }

    operator fun setValue(
      thisRef: Any?,
      property: KProperty<*>,
      value: Int,
    ) {
      if (value == -1) MPVLib.setPropertyString(name, "no") else MPVLib.setPropertyInt(name, value)
    }
  }

  var sid: Int by TrackDelegate("sid")
  var secondarySid: Int by TrackDelegate("secondary-sid")
  var aid: Int by TrackDelegate("aid")

  override fun initOptions() {
    val profile = decoderPreferences.profile.get()
    MPVLib.setOptionString("profile", profile)
    
    // Set GPU API context (Vulkan or OpenGL fallback)
    val isVulkan = decoderPreferences.useVulkan.get() && VulkanUtils.isVulkanSupported(context)
    val isGpuNext = decoderPreferences.gpuNext.get() || isVulkan
    setVo(if (isGpuNext) "gpu-next" else "gpu")
    if (isVulkan) {
      MPVLib.setOptionString("gpu-context", "androidvk")
    }

    // Determine if shaders / motion smoothing require copy-back hwdec
    val lsfgEnabled = motionPreferences.enableMotionSmoothing.get() &&
        motionPreferences.motionMethod.get() == MotionMethod.LSFG_FRAMEGEN &&
        lsfgPreferences.enableLsfg.get()
    val isFrc = motionPreferences.enableMotionSmoothing.get() &&
        motionPreferences.motionMethod.get() == MotionMethod.VULKAN_FRC
    val motionEnabled = motionPreferences.enableMotionSmoothing.get() || motionPreferences.enableFSR.get()
    val anime4kEnabled = decoderPreferences.enableAnime4K.get()
    val needsCopyHwdec = motionEnabled || anime4kEnabled || lsfgEnabled || isFrc
    if (lsfgEnabled && !NativeLsfgEngine.isEngineLoaded()) {
      motionManager.initLsfgEngine()
    }

    if (isFrc || lsfgEnabled) {
      MPVLib.setOptionString("target-colorspace-hint", "no")
      MPVLib.setOptionString("fbo-format", "rgba8")
      MPVLib.setOptionString("dither-depth", "8")
    }

    // Set hwdec with copy-back fallback if shaders/smoothing active, else direct surface
    val hwdecValue = if (decoderPreferences.tryHWDecoding.get()) {
      if (needsCopyHwdec) "mediacodec-copy,mediacodec,no" else "mediacodec,mediacodec-copy,no"
    } else {
      "no"
    }
    MPVLib.setOptionString("hwdec", hwdecValue)
    MPVLib.setOptionString("hwdec-codecs", "all")

    if (decoderPreferences.useYUV420P.get()) {
      MPVLib.setOptionString("vf", "format=yuv420p")
    }
    
    // Cap demuxer cache for mobile to prevent memory issues
    val cacheMegs = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.O_MR1) 64 else 32
    MPVLib.setOptionString("demuxer-max-bytes", "${cacheMegs * 1024 * 1024}")
    MPVLib.setOptionString("demuxer-max-back-bytes", "${cacheMegs * 1024 * 1024}")
    
    val logLevel = if (advancedPreferences.verboseLogging.get()) "v" else "warn"
    MPVLib.setOptionString("msg-level", "all=$logLevel")

    MPVLib.setPropertyBoolean("keep-open", true)
    MPVLib.setPropertyBoolean("input-default-bindings", true)

    MPVLib.setOptionString("tls-verify", "yes")
    MPVLib.setOptionString("tls-ca-file", "${context.filesDir.path}/cacert.pem")

    val screenshotDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES)
    screenshotDir.mkdirs()
    MPVLib.setOptionString("screenshot-directory", screenshotDir.path)

    VideoFilters.entries.forEach {
      MPVLib.setOptionString(it.mpvProperty, it.preference(decoderPreferences).get().toString())
    }

    MPVLib.setOptionString("speed", playerPreferences.defaultSpeed.get().toString())
    MPVLib.setOptionString("vd-lavc-film-grain", "cpu")

    val preciseSeek = playerPreferences.usePreciseSeeking.get()
    MPVLib.setOptionString("hr-seek", if (preciseSeek) "yes" else "no")
    MPVLib.setOptionString("hr-seek-framedrop", if (preciseSeek) "no" else "yes")

    // Anime4K shader initialization (MUST be in initOptions, not after file load!)
    applyAnime4KShaders()

    // Motion Smoothing & FSR initialization using max panel capability
    val refreshRate = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
      context.display?.supportedModes?.maxByOrNull { it.refreshRate }?.refreshRate ?: context.display?.refreshRate ?: 60f
    } else {
      60f
    }
    motionManager.applyOptions(isInitTime = true, displayRefreshRate = refreshRate)

    setupSubtitlesOptions()
    setupAudioOptions()
  }

  // ── svpflow: motion-compensated frame rate conversion on decoded frames, before rendering ─────────────

  private val svpHandler = android.os.Handler(android.os.Looper.getMainLooper())
  private var svpMonitor: Runnable? = null
  private var svpRetry: Runnable? = null
  private var svpOutFps = 0.0
  private var svpActive: String? = null      // the filter currently in mpv's chain

  private fun svpSelected(): Boolean =
    motionPreferences.enableMotionSmoothing.get() &&
      motionPreferences.motionMethod.get() == MotionMethod.SVPFLOW &&
      decoderPreferences.tryHWDecoding.get() &&
      VulkanUtils.isVulkanSupported(context)

  private fun displayRefreshRates(): List<Float> =
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
      context.display?.supportedModes?.map { it.refreshRate } ?: emptyList()
    } else {
      emptyList()
    }

  /**
   * Adds the svpflow filter for the loaded file, or removes it when the setting is off. Idempotent: called when a file
   * loads and whenever the related preferences change. The source rate must be known, so it cannot run at init time.
   */
  fun applySvpFlow() = applySvpFlow(attempt = 0)

  private fun applySvpFlow(attempt: Int) {
    stopSvpMonitor()
    svpRetry?.let { svpHandler.removeCallbacks(it) }
    svpRetry = null
    if (!svpSelected()) return removeSvpFilter()
    // Some containers (MPEG-TS, live streams) only report their frame rate once decoding has started.
    val cfps = MPVLib.getPropertyDouble("container-fps")?.takeIf { it > 0 }
      ?: MPVLib.getPropertyDouble("estimated-vf-fps")?.takeIf { it > 0 }
    if (cfps == null) {
      removeSvpFilter()
      if (attempt < SVP_RATE_RETRIES) {
        svpRetry = Runnable { applySvpFlow(attempt + 1) }.also { svpHandler.postDelayed(it, 250) }
      } else {
        Log.w(TAG, "svpflow: source frame rate unknown, not converting")
      }
      return
    }
    val (sn, sd) = SvpTargetRate.rationalOf(cfps)
    val rate = SvpTargetRate.choose(sn, sd, displayRefreshRates(), motionPreferences.svpMatchDisplay.get())
    if (rate == null) {
      removeSvpFilter()
      Log.i(TAG, "svpflow: ${"%.3f".format(cfps)} fps needs no conversion")
      return
    }
    val quality = motionPreferences.svpQuality.get().filterName
    svpOutFps = rate.first.toDouble() / rate.second
    val filter = "lavfi=[svpflow=fps=${rate.first}/${rate.second}:quality=$quality]"
    // Two callers run when a file opens; adding the same filter again would restart it and drop frames.
    if (filter != svpActive) {
      removeSvpFilter()
      Log.w(TAG, "svpflow: $sn/$sd -> ${rate.first}/${rate.second} fps (quality $quality)")
      MPVLib.command("vf", "add", "@svp:$filter")
      svpActive = filter
      runCatching {
        MPVLib.command("show-text", "Smooth motion: %.3f → %.2f fps".format(sn.toDouble() / sd, svpOutFps), "2500")
      }
    }
    applySurfaceFrameRate(explicitFps = svpOutFps.toFloat())
    startSvpMonitor()
  }

  private fun removeSvpFilter() {
    svpActive = null
    runCatching { MPVLib.command("vf", "remove", "@svp") }
  }

  private fun startSvpMonitor() {
    val fallback = SvpFlowFallback()
    var lastLogMs = 0L
    val tick = object : Runnable {
      override fun run() {
        if (MPVLib.getPropertyBoolean("pause") == true) {
          fallback.reset()
        } else {
          val pos = MPVLib.getPropertyDouble("time-pos")
          val delayed = MPVLib.getPropertyInt("vo-delayed-frame-count")
          val dropped = MPVLib.getPropertyInt("frame-drop-count")
          val now = android.os.SystemClock.elapsedRealtime()
          if (pos != null && delayed != null && dropped != null) {
            if (now - lastLogMs >= 5000) {
              lastLogMs = now
              Log.w(TAG, "svpflow: out=%.1f fps delayed=%d dropped=%d".format(MPVLib.getPropertyDouble("estimated-vf-fps") ?: -1.0, delayed, dropped))
            }
            if (fallback.onSample(now, (pos * svpOutFps).toLong(), delayed.toLong(), dropped.toLong())) {
              Log.w(TAG, "svpflow cannot keep up (delayed=$delayed dropped=$dropped), turning it off")
              removeSvpFilter()
              android.widget.Toast.makeText(context, "Smooth motion turned off: this device cannot keep up", android.widget.Toast.LENGTH_LONG).show()
              svpMonitor = null
              applySurfaceFrameRate()
              return
            }
          }
        }
        svpHandler.postDelayed(this, 1000)
      }
    }
    svpMonitor = tick
    svpHandler.postDelayed(tick, 1000)
  }

  private companion object SvpConsts {
    const val SVP_RATE_RETRIES = 20        // x 250 ms
  }

  private fun stopSvpMonitor() {
    svpMonitor?.let { svpHandler.removeCallbacks(it) }
    svpMonitor = null
  }

  override fun observeProperties() {
    for ((name, format) in observedProps) MPVLib.observeProperty(name, format)
  }

  override fun postInitOptions() {
    when (decoderPreferences.debanding.get()) {
      Debanding.None -> {}
      Debanding.CPU -> MPVLib.command("vf", "add", "@deband:gradfun=radius=12")
      Debanding.GPU -> MPVLib.setOptionString("deband", "yes")
    }

    advancedPreferences.enabledStatisticsPage.get().let {
      if (it != 0) {
        MPVLib.command("script-binding", "stats/display-stats-toggle")
        MPVLib.command("script-binding", "stats/display-page-$it")
      }
    }
  }

  @Suppress("ReturnCount", "DEPRECATION")
  fun onKey(event: KeyEvent): Boolean {
    if (event.action == KeyEvent.ACTION_MULTIPLE || KeyEvent.isModifierKey(event.keyCode)) {
      return false
    }

    var mapped = KeyMapping[event.keyCode]
    if (mapped == null) {
      // Fallback to produced glyph
      if (!event.isPrintingKey) {
        return false
      }

      val ch = event.unicodeChar
      if (ch.and(KeyCharacterMap.COMBINING_ACCENT) != 0) {
        return false // dead key
      }
      mapped = ch.toChar().toString()
    }

    if (event.repeatCount > 0) {
      return true
    }

    val mod: MutableList<String> = mutableListOf()
    event.isShiftPressed && mod.add("shift")
    event.isCtrlPressed && mod.add("ctrl")
    event.isAltPressed && mod.add("alt")
    event.isMetaPressed && mod.add("meta")

    val action = if (event.action == KeyEvent.ACTION_DOWN) "keydown" else "keyup"
    mod.add(mapped)
    MPVLib.command(action, mod.joinToString("+"))

    return true
  }

  private val observedProps =
    mapOf(
      "pause" to MPVLib.MpvFormat.MPV_FORMAT_FLAG,
      "paused-for-cache" to MPVLib.MpvFormat.MPV_FORMAT_FLAG,
      "video-params/aspect" to MPVLib.MpvFormat.MPV_FORMAT_DOUBLE,
      "video-params/w" to MPVLib.MpvFormat.MPV_FORMAT_INT64,
      "video-params/h" to MPVLib.MpvFormat.MPV_FORMAT_INT64,
      "eof-reached" to MPVLib.MpvFormat.MPV_FORMAT_FLAG,
      "user-data/mpvex/show_text" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/toggle_ui" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/show_panel" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/set_button_title" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/reset_button_title" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/toggle_button" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/seek_by" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/seek_to" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/seek_by_with_text" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/seek_to_with_text" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
      "user-data/mpvex/software_keyboard" to MPVLib.MpvFormat.MPV_FORMAT_STRING,
    )

  private fun setupAudioOptions() {
    // Disable MPV's automatic audio selection
    // App will handle track selection manually via TrackSelector to respect user choices
    MPVLib.setOptionString("alang", "")
    MPVLib.setOptionString("audio-delay", (audioPreferences.defaultAudioDelay.get() / 1000.0).toString())
    MPVLib.setOptionString("audio-pitch-correction", audioPreferences.audioPitchCorrection.get().toString())
    MPVLib.setOptionString("volume-max", (audioPreferences.volumeBoostCap.get() + 100).toString())
    
    // Volume normalization using dynamic audio normalization filter
    if (audioPreferences.volumeNormalization.get()) {
      MPVLib.setOptionString("af", "dynaudnorm")
    }
  }

  // Setup
  private fun setupSubtitlesOptions() {
    // Disable MPV's automatic subtitle selection
    // App will handle track selection manually via TrackSelector to respect user choices
    MPVLib.setOptionString("slang", "")
    MPVLib.setOptionString("sub-auto", "no")
    MPVLib.setOptionString("sub-file-paths", "")
    MPVLib.setOptionString("subs-fallback", "no")

    val fontsDirPath = "${context.filesDir.path}/fonts/"
    MPVLib.setOptionString("sub-fonts-dir", fontsDirPath)
    
    // Delay and speed for both primary and secondary
    val subDelay = (subtitlesPreferences.defaultSubDelay.get() / 1000.0).toString()
    val subSpeed = subtitlesPreferences.defaultSubSpeed.get().toString()
    MPVLib.setOptionString("sub-delay", subDelay)
    MPVLib.setOptionString("sub-speed", subSpeed)
    MPVLib.setOptionString("secondary-sub-delay", subDelay)
    MPVLib.setOptionString("secondary-sub-speed", subSpeed)

    val preferredFont = subtitlesPreferences.font.get()
    if (preferredFont.isNotBlank()) {
      MPVLib.setOptionString("sub-font", preferredFont)
      MPVLib.setOptionString("secondary-sub-font", preferredFont)
    }
    // If blank, MPV uses its default font

    if (subtitlesPreferences.overrideAssSubs.get()) {
      MPVLib.setOptionString("sub-ass-override", "force")
      MPVLib.setOptionString("sub-ass-justify", "yes")
      MPVLib.setOptionString("secondary-sub-ass-override", "force")
    } else {
      MPVLib.setOptionString("sub-ass-override", "no")
      MPVLib.setOptionString("secondary-sub-ass-override", "no")
    }

    // Typography and styling for both primary and secondary
    val fontSize = subtitlesPreferences.fontSize.get().toString()
    val bold = if (subtitlesPreferences.bold.get()) "yes" else "no"
    val italic = if (subtitlesPreferences.italic.get()) "yes" else "no"
    val justify = subtitlesPreferences.justification.get().value
    val textColor = subtitlesPreferences.textColor.get().toColorHexString()
    val backgroundColor = subtitlesPreferences.backgroundColor.get().toColorHexString()
    val borderColor = subtitlesPreferences.borderColor.get().toColorHexString()
    val borderSize = subtitlesPreferences.borderSize.get().toString()
    val borderStyle = subtitlesPreferences.borderStyle.get().value
    val shadowOffset = subtitlesPreferences.shadowOffset.get().toString()
    val subPos = subtitlesPreferences.subPos.get().toString()
    val subScale = subtitlesPreferences.subScale.get().toString()

    MPVLib.setOptionString("sub-font-size", fontSize)
    MPVLib.setOptionString("sub-bold", bold)
    MPVLib.setOptionString("sub-italic", italic)
    MPVLib.setOptionString("sub-justify", justify)
    MPVLib.setOptionString("sub-color", textColor)
    MPVLib.setOptionString("sub-back-color", backgroundColor)
    MPVLib.setOptionString("sub-border-color", borderColor)
    MPVLib.setOptionString("sub-border-size", borderSize)
    MPVLib.setOptionString("sub-border-style", borderStyle)
    MPVLib.setOptionString("sub-shadow-offset", shadowOffset)
    MPVLib.setOptionString("sub-scale", subScale)
    MPVLib.setOptionString("sub-pos", subPos)
    
    MPVLib.setOptionString("secondary-sub-font-size", fontSize)
    MPVLib.setOptionString("secondary-sub-bold", bold)
    MPVLib.setOptionString("secondary-sub-italic", italic)
    MPVLib.setOptionString("secondary-sub-justify", justify)
    MPVLib.setOptionString("secondary-sub-color", textColor)
    MPVLib.setOptionString("secondary-sub-back-color", backgroundColor)
    MPVLib.setOptionString("secondary-sub-border-color", borderColor)
    MPVLib.setOptionString("secondary-sub-border-size", borderSize)
    MPVLib.setOptionString("secondary-sub-border-style", borderStyle)
    MPVLib.setOptionString("secondary-sub-shadow-offset", shadowOffset)
    MPVLib.setOptionString("secondary-sub-scale", subScale)
    // Position secondary subtitle at top (10) instead of bottom to avoid overlap with primary
    MPVLib.setOptionString("secondary-sub-pos", "10")

    val scaleByWindow = if (subtitlesPreferences.scaleByWindow.get()) "yes" else "no"
    MPVLib.setOptionString("sub-scale-by-window", scaleByWindow)
    MPVLib.setOptionString("sub-use-margins", scaleByWindow)
    MPVLib.setOptionString("secondary-sub-scale-by-window", scaleByWindow)
    MPVLib.setOptionString("secondary-sub-use-margins", scaleByWindow)
  }


  fun applyAnime4KShaders() {
    runCatching {
      val enabled = decoderPreferences.enableAnime4K.get()
      if (!enabled) {
        return
      }
      
      // Anime4K requires the legacy GPU path unless gpu-next is running on Vulkan.
      val gpuNextActive = decoderPreferences.gpuNext.get()
      val useVulkan = decoderPreferences.useVulkan.get()
      if (gpuNextActive && !useVulkan) {
        return  // Abort shader loading to prevent incompatible state
      }
      
      // Initialize shader files if needed - THIS IS CRITICAL!
      if (!anime4kManager.initialize()) {
        return
      }
      
      // Get preferences
      val modeStr = decoderPreferences.anime4kMode.get()
      
      // Check if mode is OFF - if so, don't apply any shaders
      if (modeStr == "OFF") {
        return  // Exit early - user wants it OFF
      }
      
      // Parse user's selected mode
      val mode = try {
          Anime4KManager.Mode.valueOf(modeStr)
      } catch (e: IllegalArgumentException) {
          Anime4KManager.Mode.OFF
      }
      
      val qualityStr = decoderPreferences.anime4kQuality.get()
      val quality = try {
        Anime4KManager.Quality.valueOf(qualityStr)
      } catch (e: IllegalArgumentException) {
        Anime4KManager.Quality.BALANCED
      }
      
      // Get shader chain from manager
      val shaderChain = anime4kManager.getShaderChain(mode, quality)
      
      if (shaderChain.isNotEmpty()) {
        // OpenGL-only tuning should not be pushed onto the Vulkan backend.
        if (!useVulkan) {
          MPVLib.setOptionString("opengl-pbo", "yes")
          MPVLib.setOptionString("opengl-early-flush", "no")
        }
        MPVLib.setOptionString("vd-lavc-dr", "yes")
        
        // Apply shaders (MUST use setOptionString in initOptions!)
        MPVLib.setOptionString("glsl-shaders", shaderChain)
      }
    }.onFailure {
      // Don't crash - just continue without shaders
    }
  }
}
