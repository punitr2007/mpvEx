package app.marlboroadvance.mpvex.domain.frc

import android.content.Context
import android.graphics.PixelFormat
import android.hardware.HardwareBuffer
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.view.Surface
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/**
 * FrcSession manages the Vulkan compute frame interpolation pipeline inside mpvEx.
 *
 * Pipeline Flow:
 * mpv (mediacodec-copy / vo=gpu-next) -> ImageReader Surface (AHardwareBuffer)
 * NativeFrcEngine (Vulkan Compute: Flow + Filter + Warp) -> Output Surface (Player SurfaceView)
 */
class FrcSession(
    private val context: Context,
) {
    companion object {
        private const val TAG = "FrcSession"
    }

    private val _stats = MutableStateFlow(NativeFrcEngine.FrcStats())
    val stats: StateFlow<NativeFrcEngine.FrcStats> = _stats

    private val _isActive = MutableStateFlow(false)
    val isActive: StateFlow<Boolean> = _isActive

    private var imageReader: ImageReader? = null
    private var handlerThread: HandlerThread? = null
    private var handler: Handler? = null
    private var surfaceW = 0
    private var surfaceH = 0
    private var capturedFrameCount = 0L

    val inputSurface: Surface? get() = imageReader?.surface

    fun prepareInputSurface(width: Int, height: Int): Surface {
        if (imageReader != null && surfaceW == width && surfaceH == height && imageReader?.surface?.isValid == true) {
            return imageReader!!.surface
        }
        stop()
        surfaceW = width
        surfaceH = height
        capturedFrameCount = 0L

        val thread = HandlerThread("frc-capture-loop").also { it.start() }
        val h = Handler(thread.looper)
        handlerThread = thread
        handler = h

        val reader = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.TIRAMISU) {
            try {
                Log.i(TAG, "prepareInputSurface: ${width}x${height} configuring ImageReader with RGBA_1010102 (0x2b)")
                ImageReader.Builder(width, height)
                    .setMaxImages(5)
                    .setDefaultHardwareBufferFormat(HardwareBuffer.RGBA_1010102)
                    .setUsage(HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_GPU_COLOR_OUTPUT)
                    .build()
            } catch (e: Exception) {
                Log.w(TAG, "ImageReader with RGBA_1010102 failed, falling back to RGBA_8888", e)
                try {
                    ImageReader.Builder(width, height)
                        .setMaxImages(5)
                        .setDefaultHardwareBufferFormat(HardwareBuffer.RGBA_8888)
                        .setUsage(HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_GPU_COLOR_OUTPUT)
                        .build()
                } catch (e2: Exception) {
                    ImageReader.newInstance(
                        width, height,
                        PixelFormat.RGBA_8888,
                        5,
                        HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_GPU_COLOR_OUTPUT
                    )
                }
            }
        } else {
            val format = PixelFormat.RGBA_8888
            try {
                ImageReader.newInstance(
                    width, height,
                    format,
                    5,
                    HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_GPU_COLOR_OUTPUT
                )
            } catch (e: Exception) {
                Log.e(TAG, "Failed creating ImageReader with USAGE flags, using basic fallback", e)
                ImageReader.newInstance(width, height, format, 5)
            }
        }
        imageReader = reader

        reader.setOnImageAvailableListener({ imgReader ->
            val image = runCatching { imgReader.acquireNextImage() }.getOrNull()
            if (image == null) return@setOnImageAvailableListener
            try {
                val hb = image.hardwareBuffer
                if (hb != null && _isActive.value) {
                    val count = ++capturedFrameCount
                    if (count <= 10L || count % 60L == 0L) {
                        Log.i(TAG, "FRC captured frame #$count: ${hb.width}x${hb.height} ts=${image.timestamp}")
                    }
                    NativeFrcEngine.pushFrame(hb, image.timestamp)
                    hb.close()
                }
            } catch (t: Throwable) {
                Log.e(TAG, "Error in FRC onImageAvailableListener", t)
            } finally {
                image.close()
            }
        }, h)

        return reader.surface
    }

    fun startContext(
        outputSurface: Surface,
        width: Int,
        height: Int,
        multiplier: Int = 2,
    ): Boolean {
        if (_isActive.value) {
            updateOutputSurface(outputSurface, width, height)
            return true
        }

        CoroutineScope(Dispatchers.Default).launch {
            try {
                if (!NativeFrcEngine.isEngineLoaded()) {
                    if (!NativeFrcEngine.load()) {
                        Log.e(TAG, "startContext: FRC native engine failed to load")
                        return@launch
                    }
                }

                Log.i(TAG, "Initializing NativeFrcEngine in background: ${width}x${height}, mult=$multiplier")
                val ok = NativeFrcEngine.initContext(width, height, multiplier)
                if (!ok) {
                    Log.e(TAG, "NativeFrcEngine.initContext failed")
                    return@launch
                }

                NativeFrcEngine.setOutputSurface(outputSurface)
                _isActive.value = true
                Log.i(TAG, "FRC Vulkan session started successfully: ${width}x${height}, mult=${multiplier}")
            } catch (t: Throwable) {
                Log.e(TAG, "Error in startContext background initialization", t)
            }
        }
        return true
    }

    fun updateOutputSurface(surface: Surface, w: Int = surfaceW, h: Int = surfaceH) {
        surfaceW = w
        surfaceH = h
        if (_isActive.value) {
            NativeFrcEngine.setOutputSurface(surface)
        }
    }

    fun refreshStats() {
        if (!_isActive.value) return
        _stats.value = NativeFrcEngine.getStats()
    }

    fun stop() {
        if (_isActive.value) {
            NativeFrcEngine.destroyContext()
            imageReader?.close()
            imageReader = null
            handlerThread?.quitSafely()
            handlerThread = null
            handler = null
            _isActive.value = false
            _stats.value = NativeFrcEngine.FrcStats()
            Log.i(TAG, "FRC session stopped")
        }
    }
}

