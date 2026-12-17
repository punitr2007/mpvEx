package app.marlboroadvance.mpvex.domain.lsfg

import android.content.Context
import android.graphics.PixelFormat
import android.hardware.HardwareBuffer
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Log
import android.view.Surface
import app.marlboroadvance.mpvex.preferences.LsfgPreferences
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.withContext
import java.io.File
import java.security.MessageDigest

/**
 * LsfgSession manages the complete lifecycle of LSFG frame generation inside mpvEx.
 *
 * Pipeline:
 * mpv (mediacodec-copy / vo_gpu) → ImageReader Surface → HardwareBuffer → LSFG pushFrame()
 * LSFG Vulkan Render Loop → Output Surface (player SurfaceView)
 */
class LsfgSession(
    private val context: Context,
    private val prefs:   LsfgPreferences,
) {
    companion object {
        private const val TAG        = "LsfgSession"
        const val SPIRV_DIR          = "spirv"
        const val DEFAULT_DLL_PATH   = "/sdcard/Download/Lossless.dll"
        const val ALT_DLL_PATH       = "/sdcard/Download/Android_LSFG_Transfer/Lossless.dll"
    }

    data class LsfgStats(
        val postedFrames:    Long   = 0L,
        val generatedFrames: Long   = 0L,
        val uniqueCaptures:  Long   = 0L,
        val avgQueueMs:      Double = 0.0,
        val avgLatencyMs:    Double = 0.0,
    )

    private val _stats = MutableStateFlow(LsfgStats())
    val stats: StateFlow<LsfgStats> = _stats

    private val _isActive = MutableStateFlow(false)
    val isActive: StateFlow<Boolean> = _isActive

    private var imageReader: ImageReader? = null
    private var handlerThread: HandlerThread? = null
    private var handler: Handler? = null
    private var surfaceW = 0
    private var surfaceH = 0

    val inputSurface: Surface? get() = imageReader?.surface
    val spirvDir: File get() = File(context.filesDir, SPIRV_DIR)

    fun areShadersReady(): Boolean {
        if (!spirvDir.exists()) return false
        val list = spirvDir.listFiles() ?: return false
        // LSFG needs at least 255.spv
        return list.any { it.name.endsWith(".spv") }
    }

    private fun sha256(file: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buf = ByteArray(8192)
            while (true) {
                val n = input.read(buf); if (n <= 0) break
                md.update(buf, 0, n)
            }
        }
        return md.digest().joinToString("") { "%02x".format(it) }
    }

    /**
     * Extract SPIR-V shaders from Lossless.dll.
     * Stages DLL to local cacheDir for reliable native fopen read.
     */
    suspend fun prepare(dllPath: String? = null): Boolean = withContext(Dispatchers.IO) {
        if (!NativeLsfgEngine.isEngineLoaded()) {
            if (!NativeLsfgEngine.load()) {
                Log.e(TAG, "prepare: LSFG native engine failed to load")
                return@withContext false
            }
        }

        if (areShadersReady()) {
            Log.i(TAG, "Shaders already cached at ${spirvDir.absolutePath}")
            return@withContext true
        }

        spirvDir.mkdirs()

        val candidatePaths = listOfNotNull(
            dllPath?.takeIf { File(it).exists() },
            DEFAULT_DLL_PATH.takeIf { File(it).exists() },
            ALT_DLL_PATH.takeIf { File(it).exists() },
            "/storage/emulated/0/Download/Lossless.dll".takeIf { File(it).exists() },
            "/storage/emulated/0/Download/Android_LSFG_Transfer/Lossless.dll".takeIf { File(it).exists() },
        )

        val resolvedDll = candidatePaths.firstOrNull()
        if (resolvedDll == null) {
            Log.e(TAG, "Lossless.dll not found. Tried paths: $dllPath, $DEFAULT_DLL_PATH, $ALT_DLL_PATH")
            return@withContext false
        }

        val dllFile = File(resolvedDll)
        val stagedFile = File(context.cacheDir, "staged_lossless.dll")

        try {
            dllFile.inputStream().use { input ->
                stagedFile.outputStream().use { output ->
                    input.copyTo(output)
                }
            }
        } catch (e: Exception) {
            Log.e(TAG, "Failed staging DLL from $resolvedDll to $stagedFile", e)
            return@withContext false
        }

        val sha = sha256(stagedFile)
        Log.i(TAG, "Extracting shaders from $resolvedDll (sha256=$sha) into ${spirvDir.absolutePath}")

        val extractCode = NativeLsfgEngine.extractShaders(stagedFile.absolutePath, sha, spirvDir.absolutePath)
        stagedFile.delete()

        Log.i(TAG, "extractShaders returned code: $extractCode")
        if (extractCode != 0) {
            Log.e(TAG, "extractShaders failed with code: $extractCode")
            return@withContext false
        }

        val probeCode = NativeLsfgEngine.probeShaders(spirvDir.absolutePath)
        Log.i(TAG, "probeShaders returned code: $probeCode")
        if (probeCode != 0) {
            Log.e(TAG, "probeShaders failed with code: $probeCode")
            return@withContext false
        }

        areShadersReady()
    }

    private var capturedFrameCount = 0L

    /**
     * Pre-allocates and returns the ImageReader input surface for frame capture.
     * Always uses PixelFormat.RGBA_8888 as Android ImageReader only supports standard formats.
     * mpv is configured with target-colorspace-hint=no to tone-map and feed RGBA_8888.
     * This allows the player to switch off the output surface BEFORE LSFG attaches Vulkan to it.
     */
    fun prepareInputSurface(width: Int, height: Int): Surface {
        if (imageReader != null && surfaceW == width && surfaceH == height && imageReader?.surface?.isValid == true) {
            return imageReader!!.surface
        }
        internalStop()
        surfaceW = width
        surfaceH = height
        capturedFrameCount = 0L

        val t = HandlerThread("lsfg-capture-loop").also { it.start() }
        val h = Handler(t.looper)
        handlerThread = t
        handler = h

        Log.i(TAG, "prepareInputSurface: ${width}x${height} format=RGBA_8888")
        val reader = try {
            ImageReader.newInstance(
                width, height,
                PixelFormat.RGBA_8888,
                5,
                HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_GPU_COLOR_OUTPUT
            )
        } catch (e: Exception) {
            Log.e(TAG, "Failed to create ImageReader with USAGE flags, falling back to basic newInstance", e)
            ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 5)
        }
        imageReader = reader

        reader.setOnImageAvailableListener({ imgReader ->
            val image = runCatching { imgReader.acquireNextImage() }.getOrNull() ?: return@setOnImageAvailableListener
            try {
                val hb = image.hardwareBuffer
                if (hb != null && _isActive.value) {
                    val count = ++capturedFrameCount
                    if (count <= 5L || count % 100L == 0L) {
                        Log.i(TAG, "Captured frame #$count: ${hb.width}x${hb.height} fmt=${hb.format} ts=${image.timestamp}")
                    }
                    NativeLsfgEngine.pushFrame(hb, image.timestamp)
                    hb.close()
                }
            } catch (t: Throwable) {
                Log.e(TAG, "Error in onImageAvailableListener", t)
            } finally {
                image.close()
            }
        }, h)

        return reader.surface
    }

    /**
     * Initialise the LSFG context and bind the Vulkan output surface.
     */
    fun startContext(
        outputSurface: Surface,
        width:  Int,
        height: Int,
    ): Boolean {
        if (!areShadersReady()) {
            Log.e(TAG, "startContext: shaders not ready — call prepare() first")
            return false
        }

        if (imageReader == null || surfaceW != width || surfaceH != height) {
            prepareInputSurface(width, height)
        }

        val rc = NativeLsfgEngine.initContext(
            cacheDir      = spirvDir.absolutePath,
            width         = width,
            height        = height,
            multiplier    = prefs.multiplier.get(),
            flowScale     = prefs.flowScale.get(),
            performance   = prefs.performanceMode.get(),
            hdr           = prefs.hdrMode.get(),
            antiArtifacts = prefs.antiArtifacts.get(),
            framegenFp16  = NativeLsfgEngine.isFp16Supported(spirvDir.absolutePath),
        )

        if (rc != 0) {
            Log.e(TAG, "initContext failed with code: $rc")
            internalStop()
            return false
        }

        NativeLsfgEngine.setOutputSurface(outputSurface, width, height)
        _isActive.value = true
        Log.i(TAG, "LSFG session successfully started: ${width}x${height}, mult=${prefs.multiplier.get()}, flow=${prefs.flowScale.get()}")
        return true
    }

    fun updateOutputSurface(surface: Surface, w: Int = surfaceW, h: Int = surfaceH) {
        surfaceW = w; surfaceH = h
        if (_isActive.value) NativeLsfgEngine.setOutputSurface(surface, w, h)
    }

    fun setAntiArtifacts(enabled: Boolean) = NativeLsfgEngine.setAntiArtifacts(enabled)
    fun setVsyncPeriodNs(periodNs: Long) = NativeLsfgEngine.setVsyncPeriodNs(periodNs)

    fun refreshStats() {
        if (!_isActive.value) return
        _stats.value = LsfgStats(
            postedFrames    = NativeLsfgEngine.getPostedFrameCount(),
            generatedFrames = NativeLsfgEngine.getGeneratedFrameCount(),
            uniqueCaptures  = NativeLsfgEngine.getUniqueCaptureCount(),
            avgQueueMs      = NativeLsfgEngine.getAverageQueueMs(),
            avgLatencyMs    = NativeLsfgEngine.getAverageLatencyMs(),
        )
    }

    private fun internalStop() {
        NativeLsfgEngine.destroyContext()
        imageReader?.close()
        imageReader = null
        handlerThread?.quitSafely()
        handlerThread = null
        handler = null
        _isActive.value = false
        _stats.value = LsfgStats()
    }

    fun stop() {
        if (_isActive.value) {
            internalStop()
            Log.i(TAG, "LSFG session stopped")
        }
    }
}
