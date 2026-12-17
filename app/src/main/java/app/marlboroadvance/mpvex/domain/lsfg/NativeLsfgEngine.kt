package app.marlboroadvance.mpvex.domain.lsfg

import android.hardware.HardwareBuffer
import android.util.Log
import android.view.Surface
import com.lsfg.android.session.NativeBridge

/**
 * Kotlin wrapper around NativeBridge (liblsfg-android.so).
 *
 * The real liblsfg-android.so exposes its JNI symbols under the
 * com.lsfg.android.session.NativeBridge class name — we just delegate to it
 * directly instead of going through a secondary dlopen() bridge.
 *
 * Architecture:
 *   NativeLsfgEngine  ──→  NativeBridge (com.lsfg.android.session)
 *                                  │
 *                          liblsfg-android.so (Vulkan LSFG 3.1)
 */
object NativeLsfgEngine {

    private const val TAG = "NativeLsfgEngine"
    private var engineLoaded = false

    /**
     * Load the engine. Idempotent — safe to call multiple times.
     * Returns true if the native library is available.
     */
    fun load(): Boolean {
        if (engineLoaded) return true
        return try {
            // Trigger class-loading of NativeBridge which calls System.loadLibrary("lsfg-android")
            val version = NativeBridge.nativeVersion()
            engineLoaded = true
            Log.i(TAG, "liblsfg-android.so loaded — version: $version")
            true
        } catch (t: Throwable) {
            Log.e(TAG, "Failed to load liblsfg-android.so", t)
            false
        }
    }

    fun isBridgeAvailable(): Boolean = try {
        Class.forName("com.lsfg.android.session.NativeBridge")
        true
    } catch (e: Exception) { false }

    fun isEngineLoaded(): Boolean = engineLoaded

    fun version(): String = if (engineLoaded) {
        runCatching { NativeBridge.nativeVersion() }.getOrDefault("unavailable")
    } else "unavailable"

    fun isFp16Supported(cacheDir: String): Boolean = engineLoaded && runCatching {
        NativeBridge.isFramegenFp16Supported(cacheDir)
    }.getOrDefault(false)

    fun isFp16Supported(): Boolean = false   // overload without cacheDir — returns false until shaders extracted

    fun isNpuAvailable(): Boolean = engineLoaded && runCatching {
        NativeBridge.isNpuAvailable()
    }.getOrDefault(false)

    fun getNpuSummary(): String = if (engineLoaded) {
        runCatching { NativeBridge.getNpuSummary() }.getOrDefault("N/A")
    } else "N/A"

    /**
     * Extract SPIR-V shaders from Lossless.dll.
     *
     * @param dllPath   Path to Lossless.dll on device storage
     * @param sha256    SHA-256 hex string of the DLL for cache invalidation
     * @param cacheDir  Absolute path to private spirv cache dir (context.filesDir/spirv)
     * @return 0 on success, negative on failure
     */
    fun extractShaders(dllPath: String, sha256: String, cacheDir: String): Int {
        if (!engineLoaded && !load()) { Log.e(TAG, "extractShaders: engine not loaded"); return -99 }
        return runCatching {
            NativeBridge.extractShaders(dllPath, sha256, cacheDir)
        }.onFailure { Log.e(TAG, "extractShaders threw", it) }.getOrDefault(-1)
    }

    /**
     * Probe cached SPIR-V shaders on the Vulkan driver.
     * @return 0 on success
     */
    fun probeShaders(cacheDir: String): Int {
        if (!engineLoaded && !load()) return -99
        return runCatching {
            NativeBridge.probeShaders(cacheDir)
        }.onFailure { Log.e(TAG, "probeShaders threw", it) }.getOrDefault(-1)
    }

    /**
     * Initialise the LSFG Vulkan render loop.
     * The real API does NOT take Surfaces — it manages its own AHB pool internally.
     * Surface is set separately via setOutputSurface().
     */
    fun initContext(
        cacheDir:         String,
        width:            Int,
        height:           Int,
        multiplier:       Int   = 2,
        flowScale:        Float = 0.5f,
        performance:      Boolean = true,
        hdr:              Boolean = false,
        antiArtifacts:    Boolean = true,
        framegenFp16:     Boolean = false,
        npuPostProcessing: Boolean = false,
        npuPreset:        Int   = 0,
        npuUpscaleFactor: Int   = 1,
        npuAmount:        Float = 0.5f,
        npuRadius:        Float = 0.5f,
        npuThreshold:     Float = 0.5f,
        npuFp16:          Boolean = false,
        cpuPostProcessing: Boolean = false,
        cpuPreset:        Int   = 0,
        cpuStrength:      Float = 0.5f,
        cpuSaturation:    Float = 1.0f,
        cpuVibrance:      Float = 0f,
        cpuVignette:      Float = 0f,
        gpuPostProcessing: Boolean = false,
        gpuStage:         Int   = 0,
        gpuMethod:        Int   = 0,
        gpuUpscaleFactor: Float = 1.0f,
        gpuSharpness:     Float = 0.5f,
        gpuStrength:      Float = 0.5f,
        targetFpsCap:     Int   = 0,
        emaAlpha:         Float = 0.1f,
        outlierRatio:     Float = 0.05f,
        vsyncSlackMs:     Float = 0.5f,
        queueDepth:       Int   = 2,
    ): Int {
        if (!engineLoaded && !load()) { Log.e(TAG, "initContext: engine not loaded"); return -99 }
        Log.i(TAG, "initContext ${width}x${height} mult=$multiplier flow=$flowScale fp16=$framegenFp16 cacheDir=$cacheDir")
        return runCatching {
            NativeBridge.initContext(
                cacheDir = cacheDir,
                width = width, height = height,
                multiplier = multiplier, flowScale = flowScale,
                performance = performance, hdr = hdr,
                antiArtifacts = antiArtifacts, framegenFp16 = framegenFp16,
                npuPostProcessing = npuPostProcessing, npuPreset = npuPreset,
                npuUpscaleFactor = npuUpscaleFactor, npuAmount = npuAmount,
                npuRadius = npuRadius, npuThreshold = npuThreshold, npuFp16 = npuFp16,
                cpuPostProcessing = cpuPostProcessing, cpuPreset = cpuPreset,
                cpuStrength = cpuStrength, cpuSaturation = cpuSaturation,
                cpuVibrance = cpuVibrance, cpuVignette = cpuVignette,
                gpuPostProcessing = gpuPostProcessing, gpuStage = gpuStage,
                gpuMethod = gpuMethod, gpuUpscaleFactor = gpuUpscaleFactor,
                gpuSharpness = gpuSharpness, gpuStrength = gpuStrength,
                targetFpsCap = targetFpsCap, emaAlpha = emaAlpha,
                outlierRatio = outlierRatio, vsyncSlackMs = vsyncSlackMs,
                queueDepth = queueDepth,
            )
        }.onFailure { Log.e(TAG, "initContext threw", it) }.getOrDefault(-1)
    }

    fun destroyContext() {
        if (engineLoaded) runCatching { NativeBridge.destroyContext() }
    }

    /**
     * Set the output surface where interpolated frames are displayed.
     * Must be called after initContext().
     */
    fun setOutputSurface(surface: Surface?, w: Int, h: Int) {
        if (engineLoaded) runCatching { NativeBridge.setOutputSurface(surface, w, h) }
    }

    // Legacy overload for older call sites (no dimensions)
    fun setOutputSurface(surface: Surface) {
        Log.w(TAG, "setOutputSurface called without w/h — using 0,0. Update call site.")
        if (engineLoaded) runCatching { NativeBridge.setOutputSurface(surface, 0, 0) }
    }

    /**
     * Push one decoded video frame into the LSFG render loop.
     * @param hardwareBuffer  The decoded frame as a HardwareBuffer
     * @param timestampNs     Presentation timestamp in nanoseconds (SystemClock.elapsedRealtimeNanos or mpv pts)
     */
    fun pushFrame(hardwareBuffer: HardwareBuffer, timestampNs: Long): Unit {
        if (!engineLoaded) {
            Log.w(TAG, "pushFrame: engine not loaded")
            return
        }
        runCatching {
            NativeBridge.pushFrame(hardwareBuffer, timestampNs)
        }.onFailure {
            Log.e(TAG, "pushFrame failed", it)
        }
    }

    // Legacy overload
    fun pushFrame(hardwareBuffer: HardwareBuffer): Int {
        if (!engineLoaded) return -1
        return runCatching {
            NativeBridge.pushFrame(hardwareBuffer, System.nanoTime())
            0
        }.getOrDefault(-1)
    }

    fun getPostedFrameCount(): Long = if (engineLoaded)
        runCatching { NativeBridge.getPostedFrameCount() }.getOrDefault(0L) else 0L

    fun getGeneratedFrameCount(): Long = if (engineLoaded)
        runCatching { NativeBridge.getGeneratedFrameCount() }.getOrDefault(0L) else 0L

    fun getUniqueCaptureCount(): Long = if (engineLoaded)
        runCatching { NativeBridge.getUniqueCaptureCount() }.getOrDefault(0L) else 0L

    fun getAverageQueueMs(): Double {
        if (!engineLoaded) return 0.0
        val out = LongArray(6)
        val n = runCatching { NativeBridge.getProfileWindowNs(out) }.getOrDefault(0)
        if (n < 6 || out[5] == 0L) return 0.0
        return out[0].toDouble() / out[5] / 1_000_000.0   // copyNs per-frame → ms
    }

    fun getAverageLatencyMs(): Double {
        if (!engineLoaded) return 0.0
        val out = LongArray(6)
        val n = runCatching { NativeBridge.getProfileWindowNs(out) }.getOrDefault(0)
        if (n < 6 || out[5] == 0L) return 0.0
        return out[4].toDouble() / out[5] / 1_000_000.0   // totalNs per-frame → ms
    }

    fun setBypass(bypass: Boolean) {
        if (engineLoaded) runCatching { NativeBridge.setBypass(bypass) }
    }

    fun setAntiArtifacts(enabled: Boolean) {
        if (engineLoaded) runCatching { NativeBridge.setAntiArtifacts(enabled) }
    }

    fun setVsyncPeriodNs(periodNs: Long) {
        if (engineLoaded) runCatching { NativeBridge.setVsyncPeriodNs(periodNs) }
    }

    fun unload() {
        // liblsfg-android.so is process-scoped; just reset our flag
        engineLoaded = false
    }
}
