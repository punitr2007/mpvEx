#include <jni.h>
#include <string>
#include <vector>
#include <chrono>
#include <android/log.h>

#include <gpu.h>
#include "rife.h"

#define TAG "RifeNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

static bool g_vulkan_initialized = false;

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    if (!g_vulkan_initialized) {
        ncnn::create_gpu_instance();
        g_vulkan_initialized = true;
        int gpu_count = ncnn::get_gpu_count();
        LOGI("JNI_OnLoad: Initialized NCNN Vulkan. Detected %d GPU(s)", gpu_count);
        for (int i = 0; i < gpu_count; i++) {
            const ncnn::GpuInfo& info = ncnn::get_gpu_info(i);
            LOGI("GPU [%d]: %s (device_id: %d, api_version: 0x%x)", i, info.device_name(), info.device_id(), info.api_version());
            LOGI("GPU [%d] Caps: fp16_packed=%d, fp16_storage=%d, fp16_arithmetic=%d, fp16_image=%d, coop_matrix=%d, khr_16bit_storage=%d",
                 i,
                 info.support_fp16_packed(),
                 info.support_fp16_storage(),
                 info.support_fp16_arithmetic(),
                 info.support_fp16_image(),
                 info.support_cooperative_matrix(),
                 info.support_VK_KHR_16bit_storage());
        }
    }
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNI_OnUnload(JavaVM* vm, void* reserved) {
    if (g_vulkan_initialized) {
        ncnn::destroy_gpu_instance();
        g_vulkan_initialized = false;
        LOGI("JNI_OnUnload: Destroyed NCNN Vulkan instance");
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_app_marlboroadvance_mpvex_domain_motion_NativeRifeEngine_nativeGetGpuCount(JNIEnv* env, jobject thiz) {
    if (!g_vulkan_initialized) {
        ncnn::create_gpu_instance();
        g_vulkan_initialized = true;
    }
    return ncnn::get_gpu_count();
}

extern "C" JNIEXPORT jstring JNICALL
Java_app_marlboroadvance_mpvex_domain_motion_NativeRifeEngine_nativeGetGpuName(JNIEnv* env, jobject thiz, jint gpuid) {
    if (!g_vulkan_initialized) {
        ncnn::create_gpu_instance();
        g_vulkan_initialized = true;
    }
    int count = ncnn::get_gpu_count();
    if (gpuid < 0 || gpuid >= count) {
        return env->NewStringUTF("Unknown GPU");
    }
    const ncnn::GpuInfo& info = ncnn::get_gpu_info(gpuid);
    return env->NewStringUTF(info.device_name());
}

extern "C" JNIEXPORT jlong JNICALL
Java_app_marlboroadvance_mpvex_domain_motion_NativeRifeEngine_nativeLoadModel(
    JNIEnv* env, jobject thiz, jstring model_dir_jstr, jint gpuid, jboolean rife_v4) {
    
    const char* model_dir_chars = env->GetStringUTFChars(model_dir_jstr, nullptr);
    std::string model_dir(model_dir_chars);
    env->ReleaseStringUTFChars(model_dir_jstr, model_dir_chars);

    LOGI("Loading RIFE model from: %s (gpuid=%d, rife_v4=%d)", model_dir.c_str(), gpuid, rife_v4);

    // RIFE constructor: gpuid, tta_mode, uhd_mode, num_threads, rife_v2, rife_v4, padding
    auto* rife = new RIFE(gpuid, false, false, 2, false, rife_v4, 32);
    int ret = rife->load(model_dir);
    if (ret != 0) {
        LOGE("Failed to load RIFE model weights from %s (code=%d)", model_dir.c_str(), ret);
        delete rife;
        return 0;
    }
    LOGI("Successfully loaded RIFE model from %s", model_dir.c_str());
    return reinterpret_cast<jlong>(rife);
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_motion_NativeRifeEngine_nativeDestroy(
    JNIEnv* env, jobject thiz, jlong handle) {
    if (handle != 0) {
        auto* rife = reinterpret_cast<RIFE*>(handle);
        delete rife;
        LOGI("Destroyed RIFE model handle: %p", rife);
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_app_marlboroadvance_mpvex_domain_motion_NativeRifeEngine_nativeBenchmarkInference(
    JNIEnv* env, jobject thiz, jlong handle, jint width, jint height, jint iterations) {
    
    if (handle == 0) {
        LOGE("Cannot benchmark: RIFE handle is null");
        return nullptr;
    }

    auto* rife = reinterpret_cast<RIFE*>(handle);
    ncnn::VulkanDevice* vkdev = ncnn::get_gpu_device(0);
    if (!vkdev) {
        LOGE("Cannot benchmark: No Vulkan GPU device found");
        return nullptr;
    }

    LOGI("Starting isolated benchmark (%dx%d, iterations=%d)", width, height, iterations);

    // Allocate synthetic planar RGB frames for Frame 0 and Frame 1
    const size_t pixel_count = static_cast<size_t>(width) * height;
    std::vector<float> src0R(pixel_count, 0.4f), src0G(pixel_count, 0.5f), src0B(pixel_count, 0.6f);
    std::vector<float> src1R(pixel_count, 0.7f), src1G(pixel_count, 0.8f), src1B(pixel_count, 0.9f);
    std::vector<float> dstR(pixel_count, 0.0f), dstG(pixel_count, 0.0f), dstB(pixel_count, 0.0f);

    ncnn::Mat in0(width, height, 3, sizeof(float), 1);
    ncnn::Mat in1(width, height, 3, sizeof(float), 1);
    float* in0R = in0.channel(0); float* in0G = in0.channel(1); float* in0B = in0.channel(2);
    float* in1R = in1.channel(0); float* in1G = in1.channel(1); float* in1B = in1.channel(2);
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            in0R[width * y + x] = 0.4f * 255.0f;
            in0G[width * y + x] = 0.5f * 255.0f;
            in0B[width * y + x] = 0.6f * 255.0f;
            in1R[width * y + x] = 0.7f * 255.0f;
            in1G[width * y + x] = 0.8f * 255.0f;
            in1B[width * y + x] = 0.9f * 255.0f;
        }
    }

    ncnn::VkAllocator* blob_vkallocator = vkdev->acquire_blob_allocator();
    ncnn::VkAllocator* staging_vkallocator = vkdev->acquire_staging_allocator();

    ncnn::Option opt;
    opt.num_threads = 2;
    opt.use_vulkan_compute = true;
    opt.use_fp16_packed = true;
    opt.use_fp16_storage = true;
    opt.blob_vkallocator = blob_vkallocator;
    opt.workspace_vkallocator = blob_vkallocator;
    opt.staging_vkallocator = staging_vkallocator;

    // 1. Pre-upload onto GPU once (Zero-copy resident state)
    ncnn::VkMat in0_gpu, in1_gpu, out_gpu;
    {
        ncnn::VkCompute cmd_upload(vkdev);
        cmd_upload.record_clone(in0, in0_gpu, opt);
        cmd_upload.record_clone(in1, in1_gpu, opt);
        cmd_upload.submit_and_wait();
    }

    // Warm-up pass on GPU
    rife->process_v4_gpu(in0_gpu, in1_gpu, out_gpu, 0.5f);

    double total_gpu_ms = 0.0;
    double min_gpu_ms = 1e9;
    double max_gpu_ms = 0.0;

    for (int i = 0; i < iterations; i++) {
        auto t0 = std::chrono::high_resolution_clock::now();
        int ret = rife->process_v4_gpu(in0_gpu, in1_gpu, out_gpu, 0.5f);
        auto t1 = std::chrono::high_resolution_clock::now();
        double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        if (ret == 0) {
            total_gpu_ms += elapsed_ms;
            if (elapsed_ms < min_gpu_ms) min_gpu_ms = elapsed_ms;
            if (elapsed_ms > max_gpu_ms) max_gpu_ms = elapsed_ms;
            LOGI("[GPU_RESIDENT_PASS %d/%d] %.2f ms", i + 1, iterations, elapsed_ms);
        } else {
            LOGE("[GPU_RESIDENT_PASS %d/%d] failed: %d", i + 1, iterations, ret);
        }
    }

    float avg_gpu_ms = static_cast<float>(total_gpu_ms / iterations);
    float min_gpu_f = static_cast<float>(min_gpu_ms);
    float max_gpu_f = static_cast<float>(max_gpu_ms);
    float gpu_fps = (avg_gpu_ms > 0.001f) ? (1000.0f / avg_gpu_ms) : 0.0f;

    // 2. Benchmark CPU-Staged Roundtrip for Comparison
    double total_staged_ms = 0.0;
    for (int i = 0; i < iterations; i++) {
        auto t0 = std::chrono::high_resolution_clock::now();
        rife->process_v4(
            src0R.data(), src0G.data(), src0B.data(),
            src1R.data(), src1G.data(), src1B.data(),
            dstR.data(), dstG.data(), dstB.data(),
            width, height, width, 0.5f
        );
        auto t1 = std::chrono::high_resolution_clock::now();
        total_staged_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    float avg_staged_ms = static_cast<float>(total_staged_ms / iterations);
    float staging_overhead_ms = avg_staged_ms - avg_gpu_ms;

    vkdev->reclaim_blob_allocator(blob_vkallocator);
    vkdev->reclaim_staging_allocator(staging_vkallocator);


    LOGI("Benchmark (%dx%d) -> GPU-Resident: %.2f ms (%.2f FPS) | CPU-Staged: %.2f ms | Staging Overhead: %.2f ms",
         width, height, avg_gpu_ms, gpu_fps, avg_staged_ms, staging_overhead_ms);

    jfloatArray result = env->NewFloatArray(6);
    jfloat metrics[6] = { avg_gpu_ms, min_gpu_f, max_gpu_f, gpu_fps, avg_staged_ms, staging_overhead_ms };
    env->SetFloatArrayRegion(result, 0, 6, metrics);
    return result;
}


