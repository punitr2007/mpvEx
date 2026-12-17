package app.marlboroadvance.mpvex.preferences

import app.marlboroadvance.mpvex.preferences.preference.PreferenceStore

/**
 * DataStore-backed LSFG settings — mirroring the Linux lsfg-vk conf.toml
 * plus Android-specific options. All preferences are hot-reloadable.
 */
class LsfgPreferences(preferenceStore: PreferenceStore) {

    /** Master switch — when false, MotionManager falls through to other methods */
    val enableLsfg = preferenceStore.getBoolean("lsfg_enabled", false)

    /** Path to Lossless.dll on device storage */
    val dllPath = preferenceStore.getString(
        "lsfg_dll_path",
        "/sdcard/Download/Lossless.dll"
    )

    /**
     * Frame multiplication factor.
     * 2 = 24fps → 48fps | 3 = 24fps → 72fps | 4 = 24fps → 96fps
     * Default 2 (safest for Adreno 735 at 1080p).
     */
    val multiplier = preferenceStore.getInt("lsfg_multiplier", 2)

    /**
     * Optical flow resolution scale.
     * 0.50 = half-resolution optical flow (recommended for mobile — 75% faster).
     * 1.00 = full-resolution (max quality, matches Linux lsfg-vk default).
     */
    val flowScale = preferenceStore.getFloat("lsfg_flow_scale", 0.5f)

    /**
     * Enable FP16 half-precision compute (Adreno 735 native FP16 units).
     * Maps to allow_fp16 = true in conf.toml. Strongly recommended.
     */
    val performanceMode = preferenceStore.getBoolean("lsfg_performance_mode", true)

    /** HDR10/HLG passthrough — needed for HDR-DV content like Chamkila */
    val hdrMode = preferenceStore.getBoolean("lsfg_hdr_mode", false)

    /** Post-process artifact suppression on scene cuts */
    val antiArtifacts = preferenceStore.getBoolean("lsfg_anti_artifacts", true)

    /** Whether shaders have been extracted from Lossless.dll */
    val shadersExtracted = preferenceStore.getBoolean("lsfg_shaders_extracted", false)

    /** Cached Lossless.dll MD5 to detect updates */
    val dllMd5 = preferenceStore.getString("lsfg_dll_md5", "")
}
