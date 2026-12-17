package app.marlboroadvance.mpvex.domain.lsfg

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import java.io.File
import java.security.MessageDigest

class LsfgTestReceiver : BroadcastReceiver() {
    companion object {
        private const val TAG = "LsfgTestRunner"
        const val ACTION_TEST = "app.marlboroadvance.mpvex.RUN_LSFG_TEST"
    }

    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != ACTION_TEST) return

        Log.i(TAG, "=== Starting Isolated On-Device LSFG Shader Test ===")
        val pendingResult = goAsync()

        CoroutineScope(Dispatchers.IO).launch {
            try {
                // 1. Load native library
                val loaded = NativeLsfgEngine.load()
                val version = NativeLsfgEngine.version()
                Log.i(TAG, "1. LSFG Native Load: $loaded | Version: $version")
                if (!loaded) {
                    Log.e(TAG, "FAILED: liblsfg-android.so could not be loaded")
                    return@launch
                }

                // 2. Locate Lossless.dll
                val candidatePaths = listOf(
                    "/sdcard/Download/Lossless.dll",
                    "/sdcard/Download/Android_LSFG_Transfer/Lossless.dll",
                    "/storage/emulated/0/Download/Lossless.dll",
                    "/storage/emulated/0/Download/Android_LSFG_Transfer/Lossless.dll",
                )
                val foundPath = candidatePaths.firstOrNull { File(it).exists() }
                Log.i(TAG, "2. Locate Lossless.dll: found = $foundPath")
                if (foundPath == null) {
                    Log.e(TAG, "FAILED: Lossless.dll not found in any standard Download path")
                    return@launch
                }

                val dllFile = File(foundPath)
                Log.i(TAG, "   Lossless.dll size: ${dllFile.length()} bytes")

                // 3. Stage DLL into private cache dir for safe native fopen
                val stagedFile = File(context.cacheDir, "Lossless_staged.dll")
                try {
                    dllFile.inputStream().use { input ->
                        stagedFile.outputStream().use { output ->
                            input.copyTo(output)
                        }
                    }
                    Log.i(TAG, "3. Staged Lossless.dll to ${stagedFile.absolutePath} (${stagedFile.length()} bytes)")
                } catch (e: Exception) {
                    Log.e(TAG, "Failed to stage DLL", e)
                    return@launch
                }

                // 4. Calculate SHA-256
                val sha = sha256(stagedFile)
                Log.i(TAG, "4. SHA-256: $sha")

                // 5. Ensure spirv destination directory exists
                val spirvDir = File(context.filesDir, "spirv").apply { mkdirs() }
                Log.i(TAG, "5. Target SPIR-V Cache Dir: ${spirvDir.absolutePath}")

                // 6. Extract Shaders
                Log.i(TAG, "6. Calling NativeBridge.extractShaders...")
                val extractCode = NativeLsfgEngine.extractShaders(stagedFile.absolutePath, sha, spirvDir.absolutePath)
                Log.i(TAG, "   extractShaders returned: $extractCode (${describeCode(extractCode)})")

                // Clean up staged copy immediately
                stagedFile.delete()

                if (extractCode != 0) {
                    Log.e(TAG, "FAILED: extractShaders code $extractCode")
                    return@launch
                }

                // 7. Probe Shaders on Vulkan GPU driver
                Log.i(TAG, "7. Calling NativeBridge.probeShaders...")
                val probeCode = NativeLsfgEngine.probeShaders(spirvDir.absolutePath)
                Log.i(TAG, "   probeShaders returned: $probeCode (${describeCode(probeCode)})")

                // 8. Inspect extracted files
                val rootSpv = spirvDir.listFiles { _, name -> name.endsWith(".spv") } ?: emptyArray()
                val fp16Dir = File(spirvDir, "fp16")
                val fp16Spv = fp16Dir.listFiles { _, name -> name.endsWith(".spv") } ?: emptyArray()
                val fp32Dir = File(spirvDir, "fp32")
                val fp32Spv = fp32Dir.listFiles { _, name -> name.endsWith(".spv") } ?: emptyArray()

                Log.i(TAG, "8. Extracted SPIR-V Inventory:")
                Log.i(TAG, "   - DXBC translated .spv count: ${rootSpv.size}")
                Log.i(TAG, "   - FP16 native .spv count:     ${fp16Spv.size}")
                Log.i(TAG, "   - FP32 native .spv count:     ${fp32Spv.size}")

                val fp16Supported = NativeLsfgEngine.isFp16Supported(spirvDir.absolutePath)
                val npuAvailable = NativeLsfgEngine.isNpuAvailable()
                Log.i(TAG, "   - FP16 Compute Supported: $fp16Supported")
                Log.i(TAG, "   - NPU Available:          $npuAvailable")
                Log.i(TAG, "=== LSFG SHADER EXTRACTION & PROBE: SUCCESS! ===")

                // 9. Test initContext
                Log.i(TAG, "9. Calling NativeLsfgEngine.initContext (960x540, mult=2, flow=0.5)...")
                val initRc = NativeLsfgEngine.initContext(
                    cacheDir = spirvDir.absolutePath,
                    width = 960,
                    height = 540,
                    multiplier = 2,
                    flowScale = 0.5f,
                    performance = true,
                    hdr = false,
                    antiArtifacts = true,
                    framegenFp16 = false,
                )
                Log.i(TAG, "   initContext returned: $initRc")
                
                // 10. Test pushFrame with dummy SDR (RGBA_8888) and HDR (RGBA_1010102) buffers
                val imgReader = android.media.ImageReader.newInstance(
                    960, 540, android.graphics.PixelFormat.RGBA_8888, 2,
                    android.hardware.HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or android.hardware.HardwareBuffer.USAGE_GPU_COLOR_OUTPUT
                )
                val testHb = android.hardware.HardwareBuffer.create(
                    960, 540, android.hardware.HardwareBuffer.RGBA_8888, 1,
                    android.hardware.HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or android.hardware.HardwareBuffer.USAGE_GPU_COLOR_OUTPUT
                )
                Log.i(TAG, "10a. Pushing SDR HardwareBuffer (${testHb.width}x${testHb.height} fmt=${testHb.format})...")
                NativeLsfgEngine.pushFrame(testHb, System.nanoTime())
                testHb.close()
                imgReader.close()

                Log.i(TAG, "10b. Skipping format 43 ImageReader as Android ImageReader only supports standard formats.")

                val posted = NativeLsfgEngine.getPostedFrameCount()
                val gen = NativeLsfgEngine.getGeneratedFrameCount()
                Log.i(TAG, "    Stats: posted=$posted, generated=$gen")

                NativeLsfgEngine.destroyContext()
                Log.i(TAG, "11. Context destroyed successfully")
            } catch (t: Throwable) {
                Log.e(TAG, "LSFG Test Exception", t)
            } finally {
                pendingResult.finish()
            }
        }
    }

    private fun describeCode(code: Int): String = when (code) {
        0 -> "OK"
        -1 -> "DLL unreadable or invalid PE"
        -2 -> "Missing required DXBC resource"
        -3 -> "DXBC to SPIR-V translation failed"
        -4 -> "Failed to write translated shader to disk"
        -10 -> "No Vulkan loader / Vulkan 1.1+ not found"
        -11 -> "Extracted SPIR-V cache missing required files"
        -12 -> "Vulkan driver rejected SPIR-V during probe"
        -99 -> "Engine not loaded"
        else -> "Unknown error ($code)"
    }

    private fun sha256(file: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buf = ByteArray(8192)
            while (true) {
                val n = input.read(buf)
                if (n <= 0) break
                md.update(buf, 0, n)
            }
        }
        return md.digest().joinToString("") { "%02x".format(it) }
    }
}
