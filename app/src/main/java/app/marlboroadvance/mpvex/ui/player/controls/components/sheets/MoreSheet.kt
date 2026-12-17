package app.marlboroadvance.mpvex.ui.player.controls.components.sheets

import android.text.format.DateUtils
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material.icons.outlined.Timer
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TimeInput
import androidx.compose.material3.rememberTimePickerState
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
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import app.marlboroadvance.mpvex.R
import app.marlboroadvance.mpvex.domain.anime4k.Anime4KManager
import app.marlboroadvance.mpvex.domain.motion.MotionManager
import app.marlboroadvance.mpvex.domain.motion.NativeRifeEngine
import app.marlboroadvance.mpvex.domain.motion.RifeModelManager
import app.marlboroadvance.mpvex.preferences.AdvancedPreferences
import app.marlboroadvance.mpvex.preferences.DecoderPreferences
import app.marlboroadvance.mpvex.preferences.MotionMethod
import app.marlboroadvance.mpvex.preferences.MotionPreferences
import app.marlboroadvance.mpvex.preferences.LsfgPreferences
import app.marlboroadvance.mpvex.preferences.MotionTargetMode
import app.marlboroadvance.mpvex.preferences.PlayerPreferences
import app.marlboroadvance.mpvex.preferences.TscaleAlgorithm
import app.marlboroadvance.mpvex.preferences.preference.collectAsState
import app.marlboroadvance.mpvex.presentation.components.PlayerSheet
import app.marlboroadvance.mpvex.ui.theme.spacing
import `is`.xyz.mpv.MPVLib
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import org.koin.compose.koinInject

@OptIn(ExperimentalLayoutApi::class, ExperimentalFoundationApi::class)
@Composable
fun MoreSheet(
  remainingTime: Int,
  onStartTimer: (Int) -> Unit,
  onDismissRequest: () -> Unit,
  onEnterFiltersPanel: () -> Unit,
  onAnime4KChanged: () -> Unit = {},
  modifier: Modifier = Modifier,
) {
  val advancedPreferences = koinInject<AdvancedPreferences>()
  val decoderPreferences = koinInject<DecoderPreferences>()
  val motionPreferences = koinInject<MotionPreferences>()
  val anime4kManager = koinInject<Anime4KManager>()
  val motionManager = koinInject<MotionManager>()
  val lsfgPreferences = koinInject<LsfgPreferences>()
  val rifeModelManager = koinInject<RifeModelManager>()
  koinInject<PlayerPreferences>()
  val statisticsPage by advancedPreferences.enabledStatisticsPage.collectAsState()
  
  val enableAnime4K by decoderPreferences.enableAnime4K.collectAsState()
  val anime4kMode by decoderPreferences.anime4kMode.collectAsState()
  val anime4kQuality by decoderPreferences.anime4kQuality.collectAsState()
  val gpuNext by decoderPreferences.gpuNext.collectAsState()
  val useVulkan by decoderPreferences.useVulkan.collectAsState()

  val motionEnabled by motionPreferences.enableMotionSmoothing.collectAsState()
  val motionMethod by motionPreferences.motionMethod.collectAsState()
  val motionTargetMode by motionPreferences.motionTargetMode.collectAsState()
  val tscaleAlgo by motionPreferences.tscaleAlgorithm.collectAsState()
  val fsrEnabled by motionPreferences.enableFSR.collectAsState()
  val fsrSharpness by motionPreferences.fsrSharpness.collectAsState()
  val selectedRifeModel by motionPreferences.selectedRifeModel.collectAsState()

  val discoveredModels = remember { rifeModelManager.getAvailableModels() }
  val installedModels = remember(discoveredModels) { discoveredModels.filter { it.isFoundOnDevice } }
  val isNativeRifeAvailable = remember { NativeRifeEngine.isAvailable() }
  val nativeGpuName = remember { if (isNativeRifeAvailable) NativeRifeEngine.getGpuName(0) else "N/A" }
  
  val context = LocalContext.current
  val scope = rememberCoroutineScope()

  val refreshDisplayRate = remember {
    if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
      context.display?.supportedModes?.maxByOrNull { it.refreshRate }?.refreshRate
        ?: context.display?.refreshRate
        ?: 60f
    } else 60f
  }

  PlayerSheet(
    onDismissRequest,
    modifier,
  ) {
    Column(
      modifier =
        Modifier
          .fillMaxWidth()
          .padding(MaterialTheme.spacing.medium)
          .verticalScroll(rememberScrollState()),
      verticalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
    ) {
      Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
      ) {
        Text(
          text = stringResource(id = R.string.player_sheets_more_title),
          style = MaterialTheme.typography.headlineMedium,
        )
        Row(
          verticalAlignment = Alignment.CenterVertically,
        ) {
          var isSleepTimerDialogShown by remember { mutableStateOf(false) }
          TextButton(onClick = { isSleepTimerDialogShown = true }) {
            Row(
              verticalAlignment = Alignment.CenterVertically,
              horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.extraSmall),
            ) {
              Icon(imageVector = Icons.Outlined.Timer, contentDescription = null)
              Text(
                text =
                  if (remainingTime == 0) {
                    stringResource(R.string.timer_title)
                  } else {
                    stringResource(
                      R.string.timer_remaining,
                      DateUtils.formatElapsedTime(remainingTime.toLong()),
                    )
                  },
              )
              if (isSleepTimerDialogShown) {
                TimePickerDialog(
                  remainingTime = remainingTime,
                  onDismissRequest = { isSleepTimerDialogShown = false },
                  onTimeSelect = onStartTimer,
                )
              }
            }
          }
          TextButton(onClick = onEnterFiltersPanel) {
            Row(
              verticalAlignment = Alignment.CenterVertically,
              horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.extraSmall),
            ) {
              Icon(imageVector = Icons.Default.Tune, contentDescription = null)
              Text(text = stringResource(id = R.string.player_sheets_filters_title))
            }
          }
        }
      }
      Text(
        text = stringResource(R.string.player_sheets_stats_page_title),
        style = MaterialTheme.typography.titleMedium,
        color = MaterialTheme.colorScheme.primary
      )
      LazyRow(
        horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
      ) {
        items(6) { page ->
          FilterChip(
            label = {
              Text(
                stringResource(
                  if (page ==
                    0
                  ) {
                    R.string.player_sheets_tracks_off
                  } else {
                    R.string.player_sheets_stats_page_chip
                  },
                  page,
                ),
              )
            },
            onClick = {
              if (page == 0) {
                if (statisticsPage != 0) {
                  MPVLib.command("script-binding", "stats/display-stats-toggle")
                }
              } else {
                if (statisticsPage == 0) {
                  MPVLib.command("script-binding", "stats/display-stats-toggle")
                }
                MPVLib.command("script-binding", "stats/display-page-$page")
                MPVLib.command("script-message-to", "stats", "display-page", page.toString())
              }
              advancedPreferences.enabledStatisticsPage.set(page)
            },
            selected = statisticsPage == page,
            leadingIcon = null,
          )
        }
      }
      
      // Shaders Controls
      if (enableAnime4K && (!gpuNext || useVulkan)) {
        // Auto-detect resolution to disable for 4K+
        val width = MPVLib.getPropertyInt("video-params/w") ?: 0
        val height = MPVLib.getPropertyInt("video-params/h") ?: 0
        val isHighRes = width >= 3840 || height >= 2160

        // Presets (Mode) - Now on Top
        Text(
            text = stringResource(R.string.anime4k_mode_title),
            style = MaterialTheme.typography.titleMedium,
            color = MaterialTheme.colorScheme.primary
        )
        
        if (isHighRes) {
            Text(
                text = "Not available for 4K/8K video",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.error,
                modifier = Modifier.padding(bottom = 4.dp)
            )
        }

        LazyRow(
          horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
        ) {
          items(Anime4KManager.Mode.entries) { mode ->
            FilterChip(
              label = { Text(stringResource(mode.titleRes)) },
              selected = anime4kMode == mode.name,
              enabled = !isHighRes,
              leadingIcon = null,
              onClick = {
                decoderPreferences.anime4kMode.set(mode.name)
                
                // Apply shaders immediately (runtime change)
                scope.launch(Dispatchers.IO) {
                  runCatching {
                    val qualityStr = decoderPreferences.anime4kQuality.get()
                    val quality = try {
                      Anime4KManager.Quality.valueOf(qualityStr)
                    } catch (e: IllegalArgumentException) {
                      Anime4KManager.Quality.BALANCED
                    }
                    val currentMode = try {
                        Anime4KManager.Mode.valueOf(mode.name)
                    } catch (e: IllegalArgumentException) {
                        Anime4KManager.Mode.OFF
                    }

                    val shaderChain = anime4kManager.getShaderChain(currentMode, quality)

                    // Use setPropertyString for runtime changes
                    MPVLib.setPropertyString("glsl-shaders", if (shaderChain.isNotEmpty()) shaderChain else "")
                    onAnime4KChanged()
                  }
                }
              }
            )
          }
        }

        Text(
            text = stringResource(R.string.anime4k_quality_title),
            style = MaterialTheme.typography.titleMedium,
            color = MaterialTheme.colorScheme.primary
        )
        LazyRow(
          horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
        ) {
          items(Anime4KManager.Quality.entries) { quality ->
             FilterChip(
              label = { Text(stringResource(quality.titleRes)) },
              selected = anime4kQuality == quality.name,
              enabled = anime4kMode != "OFF" && !isHighRes,
              leadingIcon = null,
              onClick = {
                decoderPreferences.anime4kQuality.set(quality.name)

                // Apply shaders immediately (runtime change)
                scope.launch(Dispatchers.IO) {
                  runCatching {
                    val modeStr = decoderPreferences.anime4kMode.get()
                    val modeEnum = try {
                      Anime4KManager.Mode.valueOf(modeStr)
                    } catch (e: IllegalArgumentException) {
                      Anime4KManager.Mode.OFF
                    }
                    val currentQuality = try {
                        Anime4KManager.Quality.valueOf(quality.name)
                    } catch (e: IllegalArgumentException) {
                        Anime4KManager.Quality.BALANCED
                    }

                    val shaderChain = anime4kManager.getShaderChain(modeEnum, currentQuality)

                    // Use setPropertyString for runtime changes
                    MPVLib.setPropertyString("glsl-shaders", if (shaderChain.isNotEmpty()) shaderChain else "")
                    onAnime4KChanged()
                  }
                }
              }
            )
          }
        }
      }

      // Motion Smoothing & RIFE Interpolation Quick Controls
      Text(
        text = "Motion Smoothing & Interpolation",
        style = MaterialTheme.typography.titleMedium,
        color = MaterialTheme.colorScheme.primary,
      )

      // Row 1: Primary Motion Mode
      LazyRow(
        horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
      ) {
        item {
          FilterChip(
            label = { Text("Smoothing: Off") },
            selected = !motionEnabled,
            onClick = {
              motionPreferences.enableMotionSmoothing.set(false)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
        item {
          FilterChip(
            label = { Text("Smooth ${refreshDisplayRate.toInt()}Hz") },
            selected = motionEnabled && motionMethod == MotionMethod.DISPLAY_RESAMPLE && motionTargetMode == MotionTargetMode.MATCH_DISPLAY,
            onClick = {
              motionPreferences.enableMotionSmoothing.set(true)
              motionPreferences.motionMethod.set(MotionMethod.DISPLAY_RESAMPLE)
              motionPreferences.motionTargetMode.set(MotionTargetMode.MATCH_DISPLAY)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
        item {
          FilterChip(
            label = { Text("2x Double FPS") },
            selected = motionEnabled && motionMethod == MotionMethod.DISPLAY_RESAMPLE && motionTargetMode == MotionTargetMode.DOUBLE_FPS,
            onClick = {
              motionPreferences.enableMotionSmoothing.set(true)
              motionPreferences.motionMethod.set(MotionMethod.DISPLAY_RESAMPLE)
              motionPreferences.motionTargetMode.set(MotionTargetMode.DOUBLE_FPS)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
        item {
          FilterChip(
            label = { Text("MCI 60fps Filter") },
            selected = motionEnabled && motionMethod == MotionMethod.FILTER_MCI,
            onClick = {
              motionPreferences.enableMotionSmoothing.set(true)
              motionPreferences.motionMethod.set(MotionMethod.FILTER_MCI)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
        item {
          FilterChip(
            label = { Text("LSFG FrameGen") },
            selected = motionEnabled && motionMethod == MotionMethod.LSFG_FRAMEGEN,
            onClick = {
              motionPreferences.enableMotionSmoothing.set(true)
              motionPreferences.motionMethod.set(MotionMethod.LSFG_FRAMEGEN)
              lsfgPreferences.enableLsfg.set(true)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
      }

      // Row 2: Resampling Filter Algorithm (when Display Resampling is active)
      if (motionEnabled && motionMethod == MotionMethod.DISPLAY_RESAMPLE) {
        Text(
          text = "Interpolation Filter Algorithm",
          style = MaterialTheme.typography.labelMedium,
          color = MaterialTheme.colorScheme.secondary,
        )
        LazyRow(
          horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
        ) {
          items(listOf(TscaleAlgorithm.MITCHELL, TscaleAlgorithm.SPLINE, TscaleAlgorithm.OVERSAMPLE, TscaleAlgorithm.BICUBIC)) { algo ->
            FilterChip(
              label = { Text(algo.displayName.substringBefore(" ")) },
              selected = tscaleAlgo == algo,
              onClick = {
                motionPreferences.tscaleAlgorithm.set(algo)
                scope.launch(Dispatchers.IO) {
                  motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
                }
              },
            )
          }
        }
      }

      // Row 3: FSR RCAS Upscale & Sharpening
      Text(
        text = "FSR RCAS Upscale & Sharpening",
        style = MaterialTheme.typography.labelMedium,
        color = MaterialTheme.colorScheme.secondary,
      )
      LazyRow(
        horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
      ) {
        item {
          FilterChip(
            label = { Text("FSR: Off") },
            selected = !fsrEnabled,
            onClick = {
              motionPreferences.enableFSR.set(false)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
        items(listOf(0.25f, 0.50f, 0.75f, 1.00f)) { sharpness ->
          FilterChip(
            label = { Text("FSR ${(sharpness * 100).toInt()}%") },
            selected = fsrEnabled && (kotlin.math.abs(fsrSharpness - sharpness) < 0.05f),
            onClick = {
              motionPreferences.enableFSR.set(true)
              motionPreferences.fsrSharpness.set(sharpness)
              scope.launch(Dispatchers.IO) {
                motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
              }
            },
          )
        }
      }

      // Row 4: RIFE Neural Models
      if (installedModels.isNotEmpty()) {
        Text(
          text = "RIFE Neural Model ($nativeGpuName)",
          style = MaterialTheme.typography.labelMedium,
          color = MaterialTheme.colorScheme.secondary,
        )
        LazyRow(
          horizontalArrangement = Arrangement.spacedBy(MaterialTheme.spacing.smaller),
        ) {
          items(installedModels) { model ->
            FilterChip(
              label = { Text(model.displayName.replace("RIFE ", "")) },
              selected = selectedRifeModel == model.id,
              onClick = {
                motionPreferences.selectedRifeModel.set(model.id)
                scope.launch(Dispatchers.IO) {
                  motionManager.applyOptions(isInitTime = false, displayRefreshRate = refreshDisplayRate)
                  runCatching {
                    MPVLib.command("show-text", "RIFE Model: ${model.displayName}", "2000")
                  }
                }
              },
            )
          }
        }
      }
    }
  }
}


@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
fun TimePickerDialog(
  onDismissRequest: () -> Unit,
  onTimeSelect: (Int) -> Unit,
  modifier: Modifier = Modifier,
  remainingTime: Int = 0,
) {
  Dialog(
    onDismissRequest = onDismissRequest,
    properties = DialogProperties(usePlatformDefaultWidth = false),
  ) {
    Surface(
      shape = MaterialTheme.shapes.extraLarge,
      color = MaterialTheme.colorScheme.surfaceContainerHigh,
      tonalElevation = 6.dp,
      modifier = modifier
          .width(360.dp) // Fixed wide width to fit presets
          .padding(MaterialTheme.spacing.medium),
    ) {
      Column(
        modifier =
          Modifier
            .verticalScroll(rememberScrollState())
            .padding(24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(16.dp)
      ) {
        // Header
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            modifier = Modifier.fillMaxWidth()
        ) {
            Text(
              text = stringResource(R.string.timer_title), // "Sleep Timer"
              style = MaterialTheme.typography.labelMedium,
              color = MaterialTheme.colorScheme.onSurfaceVariant
            )
            Spacer(Modifier.height(8.dp))
            Text(
              text = stringResource(R.string.timer_picker_enter_timer),
              style = MaterialTheme.typography.headlineSmall,
              color = MaterialTheme.colorScheme.onSurface
            )
        }

        val state =
          rememberTimePickerState(
            remainingTime / 3600,
            (remainingTime % 3600) / 60,
            is24Hour = true,
          )

        TimeInput(state = state)
        
        // Quick Presets
        Column(
            horizontalAlignment = Alignment.Start,
            modifier = Modifier.fillMaxWidth()
        ) {
            Text(
                "Quick Presets",
                style = MaterialTheme.typography.labelSmall,
                color = MaterialTheme.colorScheme.primary,
                modifier = Modifier.padding(bottom = 8.dp)
            )
            FlowRow(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                val presets = listOf(15, 30, 45, 60)
                presets.forEach { minutes ->
                    FilterChip(
                        selected = false,
                        onClick = { 
                            onTimeSelect(minutes * 60)
                            onDismissRequest()
                        },
                        label = { Text("${minutes}m") },
                        leadingIcon = null,
                    )
                }
            }
        }

        // Actions
        Row(
          horizontalArrangement = Arrangement.SpaceBetween,
          verticalAlignment = Alignment.CenterVertically,
          modifier = Modifier.fillMaxWidth(),
        ) {
          TextButton(onClick = {
             onTimeSelect(0)
             onDismissRequest()
          }) {
              Text(stringResource(id = R.string.generic_reset))
          }
          Spacer(Modifier.weight(1f))
          Row(
              horizontalArrangement = Arrangement.spacedBy(8.dp)
          ) {
            TextButton(onClick = onDismissRequest) {
              Text(stringResource(id = R.string.generic_cancel))
            }
            Button(
              onClick = {
                onTimeSelect(state.hour * 3600 + state.minute * 60)
                onDismissRequest()
              },
            ) {
              Text(stringResource(id = R.string.generic_ok))
            }
          }
        }
      }
    }
  }
  }




