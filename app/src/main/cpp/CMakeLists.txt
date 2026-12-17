cmake_minimum_required(VERSION 3.22.1)
project(mpvex_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fexceptions -frtti")

# ── RIFE (ncnn-Vulkan neural frame interpolation) ────────────────────────────
set(ncnn_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ncnn-android-vulkan/ncnn-20260526-android-vulkan/${ANDROID_ABI}/lib/cmake/ncnn")
find_package(ncnn REQUIRED)

add_library(mpvex_rife SHARED
    rife_jni.cpp
    rife/rife.cpp
    rife/warp.cpp
)

target_include_directories(mpvex_rife PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/rife
)

target_link_libraries(mpvex_rife PRIVATE
    ncnn
    android
    log
    vulkan
)

# ── LSFG bridge (dlopen → liblsfg-android.so prebuilt in jniLibs/) ──────────
# The prebuilt .so is bundled via src/main/jniLibs/arm64-v8a/.
# This thin bridge resolves symbols at runtime and exposes them to Kotlin.
add_library(mpvex_lsfg SHARED
    lsfg/lsfg_jni.cpp
)

target_link_libraries(mpvex_lsfg PRIVATE
    android
    log
    dl
)

# ── Clean-Room Vulkan Frame Interpolation (FRC) ─────────────────────────────
add_library(mpvex_frc SHARED
    frc/frc_jni.cpp
    frc/frc_pipeline.cpp
)

target_include_directories(mpvex_frc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frc
)

target_link_libraries(mpvex_frc PRIVATE
    android
    log
    vulkan
)
