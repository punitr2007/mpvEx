package app.marlboroadvance.mpvex.ui.preferences

import android.os.Build
import android.view.WindowManager
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.AutoFixHigh
import androidx.compose.material.icons.filled.Brightness7
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.FlashOn
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.Speed
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Slider
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import app.marlboroadvance.mpvex.R
import app.marlboroadvance.mpvex.domain.lsfg.LsfgSession
import app.marlboroadvance.mpvex.domain.lsfg.NativeLsfgEngine
import app.marlboroadvance.mpvex.preferences.LsfgPreferences
import app.marlboroadvance.mpvex.preferences.MotionMethod
import app.marlboroadvance.mpvex.preferences.MotionPreferences
import app.marlboroadvance.mpvex.preferences.MotionTargetMode
import app.marlboroadvance.mpvex.preferences.SvpQuality
import app.marlboroadvance.mpvex.preferences.TscaleAlgorithm
import app.marlboroadvance.mpvex.preferences.preference.collectAsState
import app.marlboroadvance.mpvex.presentation.Screen
import app.marlboroadvance.mpvex.ui.utils.LocalBackStack
import kotlinx.coroutines.launch
import kotlinx.serialization.Serializable
import me.zhanghai.compose.preference.ListPreference
import me.zhanghai.compose.preference.Preference
import me.zhanghai.compose.preference.ProvidePreferenceLocals
import me.zhanghai.compose.preference.SwitchPreference
import org.koin.compose.koinInject
import java.io.File
import kotlin.math.roundToInt

@Serializable
object MotionPreferencesScreen : Screen {
  @OptIn(ExperimentalMaterial3Api::class)
  @Composable
  override fun Content() {
    val preferences = koinInject<MotionPreferences>()
    val lsfgPreferences = koinInject<LsfgPreferences>()
    val backstack = LocalBackStack.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val snackbarHostState = remember { SnackbarHostState() }

    val enableMotion by preferences.enableMotionSmoothing.collectAsState()
    val method by preferences.motionMethod.collectAsState()
    val tscale by preferences.tscaleAlgorithm.collectAsState()
    val svpQuality by preferences.svpQuality.collectAsState()
    val svpMatchDisplay by preferences.svpMatchDisplay.collectAsState()
    val targetMode by preferences.motionTargetMode.collectAsState()
    val protectVfr by preferences.protectVFR.collectAsState()
    val enableFSR by preferences.enableFSR.collectAsState()
    val fsrSharpness by preferences.fsrSharpness.collectAsState()
    val rifeFastMode by preferences.rifeFastMode.collectAsState()
    val rifeTiling by preferences.rifeTiling.collectAsState()

    // Detect device screen refresh rate
    val displayRefreshRate = remember {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
        context.display?.refreshRate ?: 60f
      } else {
        @Suppress("DEPRECATION")
        (context.getSystemService(android.content.Context.WINDOW_SERVICE) as? WindowManager)
          ?.defaultDisplay?.refreshRate ?: 60f
      }
    }

    val isVulkanSupported = remember { VulkanUtils.isVulkanSupported(context) }

    // LSFG status
    val engineLoaded = NativeLsfgEngine.isEngineLoaded()
    val fp16Supported = NativeLsfgEngine.isFp16Supported()
    val engineVersion = NativeLsfgEngine.version()
    val spirvDir = remember { File(context.filesDir, LsfgSession.SPIRV_DIR) }
    var shadersExist by remember {
      mutableStateOf(spirvDir.exists() && spirvDir.listFiles()?.isNotEmpty() == true)
    }

    Scaffold(
      snackbarHost = { SnackbarHost(snackbarHostState) },
      topBar = {
        TopAppBar(
          title = {
            Text(
              text = stringResource(R.string.pref_motion_title),
              style = MaterialTheme.typography.headlineSmall,
              fontWeight = FontWeight.ExtraBold,
              color = MaterialTheme.colorScheme.primary,
            )
          },
          navigationIcon = {
            IconButton(onClick = backstack::removeLastOrNull) {
              Icon(
                Icons.AutoMirrored.Filled.ArrowBack,
                contentDescription = null,
                tint = MaterialTheme.colorScheme.secondary,
              )
            }
          },
        )
      },
    ) { padding ->
      ProvidePreferenceLocals {
        LazyColumn(
          modifier =
            Modifier
              .fillMaxSize()
              .padding(padding),
        ) {
          // Hardware Diagnostics Card
          item {
            Surface(
              modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp, vertical = 8.dp),
              color = MaterialTheme.colorScheme.surfaceContainerHigh,
              shape = MaterialTheme.shapes.medium,
            ) {
              Column(
                modifier = Modifier.padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
              ) {
                Row(
                  verticalAlignment = Alignment.CenterVertically,
                  horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                  Icon(
                    Icons.Outlined.Info,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.primary,
                  )
                  Text(
                    text = "Display: ${displayRefreshRate.roundToInt()}Hz | Vulkan: ${if (isVulkanSupported) "Supported (v1.3+)" else "Fallback (OpenGL)"}",
                    style = MaterialTheme.typography.titleSmall,
                    fontWeight = FontWeight.Bold,
                    color = MaterialTheme.colorScheme.onSurface,
                  )
                }
                Text(
                  text = stringResource(R.string.pref_motion_hwdec_notice),
                  style = MaterialTheme.typography.bodySmall,
                  color = MaterialTheme.colorScheme.outline,
                )
              }
            }
          }

          // LSFG Quick Access Card
          item {
            PreferenceCard {
              Preference(
                title = { Text("Lossless Scaling (LSFG 3.1)") },
                summary = {
                  Text(
                    if (shadersExist) "✓ Vulkan shaders ready (48 compute shaders) — Tap to configure"
                    else "⚠ Lossless.dll found, shaders need extraction — Tap to configure",
                    color = if (shadersExist) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
                  )
                },
                icon = {
                  Icon(
                    Icons.Outlined.Speed,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.primary,
                  )
                },
                onClick = { backstack.add(LsfgPreferencesScreen) },
              )
            }
          }

          // Section 1: Motion Smoothing & Temporal Resampling
          item {
            PreferenceSectionHeader(title = "Motion Smoothing")
          }

          item {
            PreferenceCard {
              SwitchPreference(
                value = enableMotion,
                onValueChange = { preferences.enableMotionSmoothing.set(it) },
                title = { Text(stringResource(R.string.pref_motion_enable_title)) },
                summary = {
                  Text(
                    stringResource(R.string.pref_motion_enable_summary),
                    color = MaterialTheme.colorScheme.outline,
                  )
                },
              )

              if (enableMotion) {
                PreferenceDivider()

                ListPreference(
                  value = method,
                  onValueChange = { 
                    preferences.motionMethod.set(it)
                    if (it == MotionMethod.LSFG_FRAMEGEN) {
                      lsfgPreferences.enableLsfg.set(true)
                    }
                  },
                  values = MotionMethod.entries,
                  title = { Text("Smoothing Engine") },
                  summary = {
                    Text(
                      "${method.displayName} — ${method.description}",
                      color = MaterialTheme.colorScheme.outline,
                    )
                  },
                )

                if (method == MotionMethod.SVPFLOW) {
                  PreferenceDivider()

                  ListPreference(
                    value = svpQuality,
                    onValueChange = { preferences.svpQuality.set(it) },
                    values = SvpQuality.entries,
                    title = { Text("Quality") },
                    summary = {
                      Text(
                        if (isVulkanSupported) svpQuality.displayName else "Not available: this device has no usable Vulkan",
                        color = MaterialTheme.colorScheme.outline,
                      )
                    },
                  )

                  PreferenceDivider()

                  SwitchPreference(
                    value = svpMatchDisplay,
                    onValueChange = { preferences.svpMatchDisplay.set(it) },
                    title = { Text("Match display refresh rate") },
                    summary = {
                      Text(
                        "Film rates play at 3x when the screen can show them evenly (23.976 fps becomes 71.93 on a 144 Hz panel). " +
                          "Off: 2x (47.95 fps) when it divides the refresh rate, otherwise 2.5x (59.94 fps). 2x shows the fewest artifacts.",
                        color = MaterialTheme.colorScheme.outline,
                      )
                    },
                  )
                }

                if (method == MotionMethod.DISPLAY_RESAMPLE) {
                  PreferenceDivider()

                  ListPreference(
                    value = tscale,
                    onValueChange = { preferences.tscaleAlgorithm.set(it) },
                    values = TscaleAlgorithm.entries,
                    title = { Text(stringResource(R.string.pref_motion_tscale_title)) },
                    summary = {
                      Text(
                        "${tscale.displayName} — ${tscale.description}",
                        color = MaterialTheme.colorScheme.outline,
                      )
                    },
                  )

                  PreferenceDivider()

                  ListPreference(
                    value = targetMode,
                    onValueChange = { preferences.motionTargetMode.set(it) },
                    values = MotionTargetMode.entries,
                    title = { Text(stringResource(R.string.pref_motion_target_mode_title)) },
                    summary = {
                      Text(
                        targetMode.displayName,
                        color = MaterialTheme.colorScheme.outline,
                      )
                    },
                  )
                }

                PreferenceDivider()

                SwitchPreference(
                  value = protectVfr,
                  onValueChange = { preferences.protectVFR.set(it) },
                  title = { Text(stringResource(R.string.pref_motion_protect_vfr_title)) },
                  summary = {
                    Text(
                      stringResource(R.string.pref_motion_protect_vfr_summary),
                      color = MaterialTheme.colorScheme.outline,
                    )
                  },
                )
              }
            }
          }

          // Section 2: LSFG Frame Generation (When LSFG is Selected)
          if (enableMotion && method == MotionMethod.LSFG_FRAMEGEN) {
            item {
              PreferenceSectionHeader(title = "LSFG Lossless Scaling Settings")
            }

            item {
              PreferenceCard {
                var dllPath by remember { mutableStateOf(lsfgPreferences.dllPath.get()) }
                val dllFile = remember(dllPath) { File(dllPath) }
                val dllExists = dllFile.exists()

                // Status Card Inside
                Card(
                  colors = CardDefaults.cardColors(
                    containerColor = if (shadersExist)
                      MaterialTheme.colorScheme.primaryContainer
                    else
                      MaterialTheme.colorScheme.secondaryContainer
                  ),
                  modifier = Modifier.padding(16.dp).fillMaxWidth()
                ) {
                  Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(
                      "LSFG Vulkan Status",
                      style = MaterialTheme.typography.labelLarge,
                      fontWeight = FontWeight.Bold,
                      color = MaterialTheme.colorScheme.onPrimaryContainer
                    )
                    Text("• Engine: ${if (engineLoaded) "Loaded (v$engineVersion)" else "Ready (auto-load)"}", style = MaterialTheme.typography.bodySmall)
                    Text("• GPU: ${if (fp16Supported) "Adreno 735 (FP16 Native)" else "Vulkan Device"}", style = MaterialTheme.typography.bodySmall)
                    Text("• Lossless.dll: ${if (dllExists) "✓ Found (${dllFile.length() / 1024} KB)" else "✗ Not found at $dllPath"}", style = MaterialTheme.typography.bodySmall)
                    Text("• Shaders: ${if (shadersExist) "✓ Ready (SPIR-V Extracted)" else "⚠ Needs Extraction (Tap Button Below)"}", style = MaterialTheme.typography.bodySmall)
                  }
                }

                // Lossless.dll path input
                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) {
                  OutlinedTextField(
                    value = dllPath,
                    onValueChange = {
                      dllPath = it
                      lsfgPreferences.dllPath.set(it)
                    },
                    label = { Text("Lossless.dll Location") },
                    supportingText = { Text("Default: /sdcard/Download/Lossless.dll") },
                    modifier = Modifier.fillMaxWidth(),
                    singleLine = true,
                  )
                }

                // Extract Shaders Action Button
                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) {
                  Button(
                    onClick = {
                      scope.launch {
                        val session = LsfgSession(context, lsfgPreferences)
                        val ok = session.prepare(dllPath)
                        shadersExist = ok
                        snackbarHostState.showSnackbar(
                          if (ok) "✓ LSFG SPIR-V shaders extracted successfully!"
                          else "✗ Shader extraction failed — check DLL file"
                        )
                      }
                    },
                    enabled = dllExists,
                    modifier = Modifier.fillMaxWidth(),
                  ) {
                    Icon(Icons.Default.Download, null, Modifier.padding(end = 8.dp))
                    Text(if (shadersExist) "Re-extract Shaders" else "Extract Shaders from DLL")
                  }
                }

                PreferenceDivider()

                // Multiplier
                var multiplier by remember { mutableStateOf(lsfgPreferences.multiplier.get()) }
                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
                  Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                  ) {
                    Text("Frame Multiplier", style = MaterialTheme.typography.bodyMedium)
                    Text(
                      when (multiplier) {
                        2 -> "2× (24fps → 48fps)"
                        3 -> "3× (24fps → 72fps)"
                        4 -> "4× (24fps → 96fps)"
                        else -> "${multiplier}×"
                      },
                      style = MaterialTheme.typography.bodyMedium,
                      color = MaterialTheme.colorScheme.primary,
                      fontWeight = FontWeight.Bold,
                    )
                  }
                  Slider(
                    value = multiplier.toFloat(),
                    onValueChange = {
                      multiplier = it.toInt()
                      lsfgPreferences.multiplier.set(it.toInt())
                    },
                    valueRange = 2f..4f,
                    steps = 1,
                  )
                }

                PreferenceDivider()

                // Optical Flow Scale
                var flowScale by remember { mutableStateOf(lsfgPreferences.flowScale.get()) }
                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
                  Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                  ) {
                    Text("Optical Flow Resolution", style = MaterialTheme.typography.bodyMedium)
                    Text(
                      "%.2f (%s)".format(flowScale, if (flowScale <= 0.5f) "Half-Res / Fast" else "Full-Res"),
                      style = MaterialTheme.typography.bodyMedium,
                      color = MaterialTheme.colorScheme.primary,
                      fontWeight = FontWeight.Bold,
                    )
                  }
                  Slider(
                    value = flowScale,
                    onValueChange = {
                      flowScale = it
                      lsfgPreferences.flowScale.set(it)
                    },
                    valueRange = 0.25f..1.0f,
                    steps = 2,
                  )
                }

                PreferenceDivider()

                // Performance Mode (FP16)
                var perfMode by remember { mutableStateOf(lsfgPreferences.performanceMode.get()) }
                SwitchPreference(
                  value = perfMode,
                  onValueChange = {
                    perfMode = it
                    lsfgPreferences.performanceMode.set(it)
                  },
                  title = { Text("Performance Mode (FP16)") },
                  summary = {
                    Text(
                      "Uses native FP16 compute shaders on Adreno 735 for 2× throughput",
                      color = MaterialTheme.colorScheme.outline,
                    )
                  },
                  icon = { Icon(Icons.Default.FlashOn, null) },
                )

                PreferenceDivider()

                // HDR Mode
                var hdrMode by remember { mutableStateOf(lsfgPreferences.hdrMode.get()) }
                SwitchPreference(
                  value = hdrMode,
                  onValueChange = {
                    hdrMode = it
                    lsfgPreferences.hdrMode.set(it)
                  },
                  title = { Text("HDR / Dolby Vision Mode") },
                  summary = {
                    Text(
                      "Preserves 10-bit HDR/HLG color gamut during frame synthesis",
                      color = MaterialTheme.colorScheme.outline,
                    )
                  },
                  icon = { Icon(Icons.Default.Brightness7, null) },
                )

                PreferenceDivider()

                // Anti-Artifacts
                var antiArtifacts by remember { mutableStateOf(lsfgPreferences.antiArtifacts.get()) }
                SwitchPreference(
                  value = antiArtifacts,
                  onValueChange = {
                    antiArtifacts = it
                    lsfgPreferences.antiArtifacts.set(it)
                  },
                  title = { Text("Anti-Artifact Suppression") },
                  summary = {
                    Text(
                      "Suppresses motion estimation artifacts on rapid scene cuts",
                      color = MaterialTheme.colorScheme.outline,
                    )
                  },
                  icon = { Icon(Icons.Default.AutoFixHigh, null) },
                )
              }
            }
          }

          // Section 3: AMD FidelityFX FSR Sharpening
          item {
            PreferenceSectionHeader(title = "Edge Enhancement & Sharpening")
          }

          item {
            PreferenceCard {
              SwitchPreference(
                value = enableFSR,
                onValueChange = { preferences.enableFSR.set(it) },
                title = { Text(stringResource(R.string.pref_motion_fsr_title)) },
                summary = {
                  Text(
                    stringResource(R.string.pref_motion_fsr_summary),
                    color = MaterialTheme.colorScheme.outline,
                  )
                },
              )

              if (enableFSR) {
                PreferenceDivider()

                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
                  Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                  ) {
                    Text(
                      text = stringResource(R.string.pref_motion_fsr_sharpness_title),
                      style = MaterialTheme.typography.bodyMedium,
                    )
                    Text(
                      text = "${(fsrSharpness * 100).roundToInt()}%",
                      style = MaterialTheme.typography.bodyMedium,
                      color = MaterialTheme.colorScheme.primary,
                      fontWeight = FontWeight.Bold,
                    )
                  }
                  Slider(
                    value = fsrSharpness,
                    onValueChange = { preferences.fsrSharpness.set(it) },
                    valueRange = 0.1f..1.0f,
                    steps = 8,
                  )
                }
              }
            }
          }

          // Section 4: RIFE Neural Models & Profiles
          item {
            PreferenceSectionHeader(title = "RIFE Neural Models")
          }

          item {
            PreferenceCard {
              SwitchPreference(
                value = rifeFastMode,
                onValueChange = { preferences.rifeFastMode.set(it) },
                title = { Text("Fast Inference Mode") },
                summary = {
                  Text(
                    "Trades minor flow precision for reduced frame latency on mobile GPUs",
                    color = MaterialTheme.colorScheme.outline,
                  )
                },
              )

              PreferenceDivider()

              SwitchPreference(
                value = rifeTiling,
                onValueChange = { preferences.rifeTiling.set(it) },
                title = { Text("Tiled Frame Splitting") },
                summary = {
                  Text(
                    "Splits 1080p/4K frames into tiles to prevent GPU VRAM exhaustion",
                    color = MaterialTheme.colorScheme.outline,
                  )
                },
              )
            }
          }

          // Section 5: Hardware Benchmark & Profiler
          item {
            PreferenceSectionHeader(title = "Hardware Profiler")
          }

          item {
            PreferenceCard {
              Preference(
                title = { Text(stringResource(R.string.pref_motion_benchmark_title)) },
                summary = {
                  Text(
                    stringResource(R.string.pref_motion_benchmark_summary),
                    color = MaterialTheme.colorScheme.outline,
                  )
                },
                icon = {
                  Icon(
                    Icons.Outlined.Speed,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.primary,
                  )
                },
                onClick = { backstack.add(MotionBenchmarkScreen) },
              )
            }
          }
        }
      }
    }
  }
}
