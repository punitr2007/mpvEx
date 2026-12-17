#include <jni.h>
#include <android/native_window_jni.h>
#include <android/hardware_buffer_jni.h>
#include <memory>
#include "frc_pipeline.h"

static std::unique_ptr<FrcPipeline> g_pipeline;

extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_frc_NativeFrcEngine_nativeInit(
    JNIEnv* env, jobject thiz, jint width, jint height, jint multiplier) {
    if (!g_pipeline) {
        g_pipeline = std::make_unique<FrcPipeline>();
    }
    return g_pipeline->init(width, height, multiplier) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_frc_NativeFrcEngine_nativeDestroy(
    JNIEnv* env, jobject thiz) {
    if (g_pipeline) {
        g_pipeline->destroy();
        g_pipeline.reset();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_frc_NativeFrcEngine_nativeSetOutputSurface(
    JNIEnv* env, jobject thiz, jobject surface) {
    if (!g_pipeline) return;

    if (surface) {
        ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
        g_pipeline->setOutputWindow(window);
    } else {
        g_pipeline->setOutputWindow(nullptr);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_frc_NativeFrcEngine_nativePushFrame(
    JNIEnv* env, jobject thiz, jobject hardwareBuffer, jlong timestampNs) {
    if (!g_pipeline || !hardwareBuffer) return JNI_FALSE;

    AHardwareBuffer* ahb = AHardwareBuffer_fromHardwareBuffer(env, hardwareBuffer);
    if (!ahb) return JNI_FALSE;

    bool ok = g_pipeline->pushFrame(ahb, timestampNs);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jdoubleArray JNICALL
Java_app_marlboroadvance_mpvex_domain_frc_NativeFrcEngine_nativeGetStats(
    JNIEnv* env, jobject thiz) {
    jdoubleArray arr = env->NewDoubleArray(4);
    if (!arr) return nullptr;

    if (g_pipeline) {
        FrcStats s = g_pipeline->getStats();
        jdouble buf[4] = {
            static_cast<jdouble>(s.postedFrames),
            static_cast<jdouble>(s.generatedFrames),
            s.lastGpuComputeMs,
            s.avgGpuComputeMs,
        };
        env->SetDoubleArrayRegion(arr, 0, 4, buf);
    } else {
        jdouble buf[4] = { 0.0, 0.0, 0.0, 0.0 };
        env->SetDoubleArrayRegion(arr, 0, 4, buf);
    }
    return arr;
}

