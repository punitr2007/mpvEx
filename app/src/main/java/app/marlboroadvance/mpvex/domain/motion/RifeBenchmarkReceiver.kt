package app.marlboroadvance.mpvex.domain.motion

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log
import app.marlboroadvance.mpvex.preferences.MotionPreferences
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import org.koin.java.KoinJavaComponent
import java.io.File

class RifeBenchmarkReceiver : BroadcastReceiver() {
  companion object {
    private const val TAG = "RifeBenchmarkRunner"
    const val ACTION_RUN_BENCHMARK = "app.marlboroadvance.mpvex.RUN_RIFE_BENCHMARK"
  }

  override fun onReceive(context: Context, intent: Intent) {
    if (intent.action != ACTION_RUN_BENCHMARK) return

    Log.i(TAG, "=== Starting Isolated On-Device RIFE Benchmark Runner ===")
    val isAvailable = NativeRifeEngine.isAvailable()
    val gpuCount = NativeRifeEngine.getGpuCount()
    val gpuName = NativeRifeEngine.getGpuName(0)
    Log.i(TAG, "Native RIFE Loaded: $isAvailable | GPU Count: $gpuCount | GPU Name: $gpuName")

    val rifeModelManager = try {
      KoinJavaComponent.get<RifeModelManager>(RifeModelManager::class.java)
    } catch (e: Throwable) {
      RifeModelManager(context, KoinJavaComponent.get(MotionPreferences::class.java))
    }
    val models = rifeModelManager.getAvailableModels()
    val installed = models.filter { it.isFoundOnDevice }.sortedBy { it.binSizeBytes }
    Log.i(TAG, "Discovered ${models.size} models (${installed.size} installed on device)")

    val pendingResult = goAsync()

    CoroutineScope(Dispatchers.Default).launch {
      try {
        val resolutions = listOf(
          "480p" to Pair(854, 480),
          "540p" to Pair(960, 540),
          "720p" to Pair(1280, 720),
          "1080p" to Pair(1920, 1080),
        )

        val sb = StringBuilder()
        sb.appendLine("=================================================================")
        sb.appendLine("ON-DEVICE RIFE NEURAL INFERENCE BENCHMARK REPORT")
        sb.appendLine("Device: ${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL} (${android.os.Build.HARDWARE})")
        sb.appendLine("GPU: $gpuName (Vulkan 1.3+ NCNN FP16 Compute)")
        sb.appendLine("=================================================================")

        for (model in installed) {
          sb.appendLine("\nModel: ${model.displayName} [${model.id}] (${model.binSizeBytes / 1024 / 1024}MB)")
          sb.appendLine("Path: ${model.directoryPath}")
          sb.appendLine("---------------------------------------------------------------------------------------------------------")
          sb.appendLine(String.format("%-8s | %-14s | %-12s | %-14s | %-12s | %-10s", "Res", "GPU Resident", "GPU FPS", "CPU Staged", "Staging O/H", "Real-Time?"))
          sb.appendLine("---------------------------------------------------------------------------------------------------------")

          val handle = NativeRifeEngine.loadModel(model.directoryPath, gpuid = 0, rifeV4 = true)
          if (handle == 0L) {
            sb.appendLine("FAILED TO LOAD MODEL")
            continue
          }

          try {
            for ((resName, dims) in resolutions) {
              val (w, h) = dims
              val result = NativeRifeEngine.benchmarkHandle(handle, w, h, iterations = 3)
              if (result != null) {
                val rtVerdict = when {
                  result.avgLatencyMs <= 16.6f -> "YES (60fps)"
                  result.avgLatencyMs <= 33.3f -> "30->60fps"
                  result.avgLatencyMs <= 41.6f -> "24->48fps"
                  else -> "NO (Offline)"
                }
                val line = String.format(
                  "%-8s | %10.2f ms | %8.2f FPS | %10.2f ms | %8.2f ms | %-10s",
                  resName,
                  result.avgLatencyMs,
                  result.throughputFps,
                  result.cpuStagedLatencyMs,
                  result.stagingOverheadMs,
                  rtVerdict
                )
                sb.appendLine(line)
                Log.i(TAG, "[BENCHMARK_ROW] ${model.displayName} @ $resName -> GPU: ${result.avgLatencyMs}ms (${result.throughputFps} FPS), CPU-Staged: ${result.cpuStagedLatencyMs}ms (Overhead: ${result.stagingOverheadMs}ms), Verdict: $rtVerdict")
              } else {
                sb.appendLine(String.format("%-8s | %-14s", resName, "FAILED"))
                Log.e(TAG, "[BENCHMARK_ROW] Failed on ${model.displayName} @ $resName")
              }
            }
          } finally {
            NativeRifeEngine.destroyModel(handle)
          }
        }


        sb.appendLine("\n=================================================================")
        val report = sb.toString()
        Log.i(TAG, "\n" + report)

        try {
          val outFile = File(context.getExternalFilesDir(null), "rife_benchmark_report.txt")
          outFile.writeText(report)
          Log.i(TAG, "Report written to: ${outFile.absolutePath}")
        } catch (e: Exception) {
          Log.e(TAG, "Failed to write report file", e)
        }
      } finally {
        pendingResult.finish()
      }
    }
  }
}
