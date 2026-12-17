package app.marlboroadvance.mpvex.domain.frc

import android.hardware.HardwareBuffer
import android.util.Log
import android.view.Surface

/**
 * Clean-Room Native Vulkan FRC (Frame Rate Conversion) Engine.
 * Loads libmpvex_frc.so and manages hardware-accelerated Vulkan compute interpolation.
 */
object NativeFrcEngine {
    private const val TAG = "NativeFrcEngine"
    private var isLoaded = false

    fun load(): Boolean {
        if (isLoaded) return true
        return try {
            System.loadLibrary("mpvex_frc")
            isLoaded = true
            Log.i(TAG, "libmpvex_frc.so loaded successfully")
            true
        } catch (t: Throwable) {
            Log.e(TAG, "Failed loading libmpvex_frc.so", t)
            false
        }
    }

    fun isEngineLoaded(): Boolean = isLoaded

    fun initContext(width: Int, height: Int, multiplier: Int = 2): Boolean {
        if (!isLoaded && !load()) return false
        return nativeInit(width, height, multiplier)
    }

    fun setOutputSurface(surface: Surface?) {
        if (isLoaded) nativeSetOutputSurface(surface)
    }

    fun pushFrame(buffer: HardwareBuffer, timestampNs: Long): Boolean {
        if (!isLoaded) return false
        return nativePushFrame(buffer, timestampNs)
    }

    fun destroyContext() {
        if (isLoaded) nativeDestroy()
    }

    data class FrcStats(
        val postedFrames: Long = 0L,
        val generatedFrames: Long = 0L,
        val lastComputeMs: Double = 0.0,
        val avgComputeMs: Double = 0.0,
    )

    fun getStats(): FrcStats {
        if (!isLoaded) return FrcStats()
        val arr = nativeGetStats()
        return if (arr != null && arr.size >= 4) {
            FrcStats(
                postedFrames = arr[0].toLong(),
                generatedFrames = arr[1].toLong(),
                lastComputeMs = arr[2],
                avgComputeMs = arr[3],
            )
        } else {
            FrcStats()
        }
    }

    private external fun nativeInit(width: Int, height: Int, multiplier: Int): Boolean
    private external fun nativeDestroy()
    private external fun nativeSetOutputSurface(surface: Surface?)
    private external fun nativePushFrame(buffer: HardwareBuffer, timestampNs: Long): Boolean
    private external fun nativeGetStats(): DoubleArray?
}

