package app.marlboroadvance.mpvex.domain.motion

import android.util.Log

data class RealInferenceResult(
  val width: Int,
  val height: Int,
  val avgLatencyMs: Float,
  val minLatencyMs: Float,
  val maxLatencyMs: Float,
  val throughputFps: Float,
  val cpuStagedLatencyMs: Float = 0f,
  val stagingOverheadMs: Float = 0f,
)

object NativeRifeEngine {
  private const val TAG = "NativeRifeEngine"
  private var isLibraryLoaded = false

  init {
    try {
      System.loadLibrary("mpvex_rife")
      isLibraryLoaded = true
      Log.i(TAG, "Successfully loaded native library libmpvex_rife.so")
    } catch (e: Throwable) {
      Log.e(TAG, "Failed to load libmpvex_rife.so", e)
      isLibraryLoaded = false
    }
  }

  fun isAvailable(): Boolean = isLibraryLoaded

  fun getGpuCount(): Int = if (isLibraryLoaded) nativeGetGpuCount() else 0
  fun getGpuName(gpuid: Int = 0): String = if (isLibraryLoaded) nativeGetGpuName(gpuid) else "N/A"

  fun loadModel(modelDir: String, gpuid: Int = 0, rifeV4: Boolean = true): Long {
    if (!isLibraryLoaded) return 0L
    return nativeLoadModel(modelDir, gpuid, rifeV4)
  }

  fun destroyModel(handle: Long) {
    if (handle != 0L) nativeDestroy(handle)
  }

  fun benchmarkHandle(handle: Long, width: Int, height: Int, iterations: Int = 5): RealInferenceResult? {
    if (handle == 0L) return null
    return try {
      val raw = nativeBenchmarkInference(handle, width, height, iterations)
      if (raw != null && raw.size >= 4) {
        RealInferenceResult(
          width = width,
          height = height,
          avgLatencyMs = raw[0],
          minLatencyMs = raw[1],
          maxLatencyMs = raw[2],
          throughputFps = raw[3],
          cpuStagedLatencyMs = if (raw.size >= 5) raw[4] else 0f,
          stagingOverheadMs = if (raw.size >= 6) raw[5] else 0f,
        )
      } else {
        null
      }
    } catch (e: Throwable) {
      Log.e(TAG, "Exception during native inference benchmark", e)
      null
    }
  }

  fun runRealBenchmark(modelDir: String, width: Int, height: Int, iterations: Int = 5, gpuid: Int = 0): RealInferenceResult? {
    val handle = loadModel(modelDir, gpuid, rifeV4 = true)
    if (handle == 0L) {
      Log.e(TAG, "Failed to load model from $modelDir")
      return null
    }
    return try {
      benchmarkHandle(handle, width, height, iterations)
    } finally {
      destroyModel(handle)
    }
  }

  suspend fun runBenchmarkAsync(
    modelDir: String,
    width: Int,
    height: Int,
    iterations: Int = 5,
    gpuid: Int = 0,
  ): RealInferenceResult? = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.Default) {
    runRealBenchmark(modelDir, width, height, iterations, gpuid)
  }

  suspend fun runFullMatrixBenchmark(
    models: List<RifeModelInfo>,
    onProgress: (modelName: String, res: String, progress: Float) -> Unit = { _, _, _ -> },
  ): Map<String, RealInferenceResult> = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.Default) {
    val results = mutableMapOf<String, RealInferenceResult>()
    val installed = models.filter { it.isFoundOnDevice }
    val resolutions = listOf(
      "480p" to Pair(854, 480),
      "540p" to Pair(960, 540),
      "720p" to Pair(1280, 720),
      "1080p" to Pair(1920, 1080),
    )
    val totalSteps = installed.size * resolutions.size
    var currentStep = 0

    for (model in installed) {
      Log.i(TAG, "Loading model once for matrix: ${model.displayName} (${model.directoryPath})")
      val handle = loadModel(model.directoryPath, gpuid = 0, rifeV4 = true)
      if (handle == 0L) {
        Log.e(TAG, "Failed to load model ${model.displayName}")
        continue
      }
      try {
        for ((resName, dims) in resolutions) {
          val (w, h) = dims
          currentStep++
          val progress = currentStep.toFloat() / totalSteps
          onProgress(model.displayName, resName, progress)
          Log.i(TAG, "[RIFE_MATRIX_START] Model: ${model.displayName} @ $resName ($w x $h)")
          
          val res = benchmarkHandle(handle, w, h, iterations = 3)
          if (res != null) {
            results["${model.id}_$resName"] = res
            Log.i(TAG, "[RIFE_MATRIX_RESULT] ${model.displayName} @ $resName -> GPU: ${res.avgLatencyMs}ms (FPS: ${res.throughputFps}), Staged: ${res.cpuStagedLatencyMs}ms (Overhead: ${res.stagingOverheadMs}ms)")
          } else {
            Log.e(TAG, "[RIFE_MATRIX_ERROR] Failed on ${model.displayName} @ $resName")
          }
        }
      } finally {
        destroyModel(handle)
      }
    }
    results
  }

  private external fun nativeGetGpuCount(): Int
  private external fun nativeGetGpuName(gpuid: Int): String
  private external fun nativeLoadModel(modelDir: String, gpuid: Int, rifeV4: Boolean): Long
  private external fun nativeDestroy(handle: Long)
  private external fun nativeBenchmarkInference(handle: Long, width: Int, height: Int, iterations: Int): FloatArray?
}

