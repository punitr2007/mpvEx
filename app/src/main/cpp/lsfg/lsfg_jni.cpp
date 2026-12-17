/**
 * lsfg_jni.cpp — JNI bridge: mpvEx (Kotlin) → liblsfg-android.so
 *
 * We dlopen() liblsfg-android.so at runtime so it can live as a prebuilt
 * inside jniLibs without polluting the CMake link graph. Symbols are
 * resolved lazily on NativeLsfgEngine.load().
 *
 * JNI methods registered under:
 *   app.marlboroadvance.mpvex.domain.lsfg.NativeLsfgEngine
 */

#include <jni.h>
#include <android/log.h>
#include <android/hardware_buffer.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <string>

#define TAG  "LsfgNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  TAG, __VA_ARGS__)

// ── Symbol table ─────────────────────────────────────────────────────────────
struct LsfgFnTable {
    jint     (*initContext)(JNIEnv*, jobject, jobject, jobject, jint, jfloat, jboolean, jboolean, jboolean, jint, jint) = nullptr;
    void     (*destroyContext)(JNIEnv*, jobject) = nullptr;
    void     (*setOutputSurface)(JNIEnv*, jobject, jobject) = nullptr;
    jint     (*pushFrame)(JNIEnv*, jobject, jobject) = nullptr;
    jstring  (*nativeVersion)(JNIEnv*, jobject) = nullptr;
    jboolean (*isFramegenFp16Supported)(JNIEnv*, jobject) = nullptr;
    jstring  (*extractShaders)(JNIEnv*, jobject, jstring, jstring) = nullptr;
    jlong    (*getPostedFrameCount)(JNIEnv*, jobject) = nullptr;
    jlong    (*getGeneratedFrameCount)(JNIEnv*, jobject) = nullptr;
    jboolean (*isNpuAvailable)(JNIEnv*, jobject) = nullptr;
};

static void*       g_lib    = nullptr;
static LsfgFnTable g_fn;
static bool        g_loaded = false;

template<typename F>
static bool sym(void* h, const char* name, F& out, bool required = true) {
    out = reinterpret_cast<F>(dlsym(h, name));
    if (!out) {
        if (required) LOGE("Missing required symbol: %s", name);
        else          LOGW("Optional symbol absent: %s", name);
        return !required;
    }
    return true;
}

// ── Load ─────────────────────────────────────────────────────────────────────
extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeLoad(JNIEnv*, jobject) {
    if (g_loaded) return JNI_TRUE;

    g_lib = dlopen("liblsfg-android.so", RTLD_NOW | RTLD_GLOBAL);
    if (!g_lib) { LOGE("dlopen failed: %s", dlerror()); return JNI_FALSE; }

    bool ok = true;
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_initContext",             g_fn.initContext);
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_destroyContext",          g_fn.destroyContext);
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_setOutputSurface",        g_fn.setOutputSurface);
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_pushFrame",               g_fn.pushFrame);
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_nativeVersion",           g_fn.nativeVersion);
    ok &= sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_isFramegenFp16Supported", g_fn.isFramegenFp16Supported);
    // optional
    sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_extractShaders",        g_fn.extractShaders,       false);
    sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_getPostedFrameCount",   g_fn.getPostedFrameCount,  false);
    sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_getGeneratedFrameCount",g_fn.getGeneratedFrameCount,false);
    sym(g_lib, "Java_com_lsfg_android_session_NativeBridge_isNpuAvailable",        g_fn.isNpuAvailable,       false);

    if (!ok) { dlclose(g_lib); g_lib = nullptr; return JNI_FALSE; }
    g_loaded = true;
    LOGI("liblsfg-android.so loaded successfully");
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeUnload(JNIEnv*, jobject) {
    if (g_lib) { dlclose(g_lib); g_lib = nullptr; g_fn = {}; g_loaded = false; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeIsLoaded(JNIEnv*, jobject) {
    return g_loaded ? JNI_TRUE : JNI_FALSE;
}

// ── Forwarding stubs ─────────────────────────────────────────────────────────
extern "C" JNIEXPORT jstring JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeVersion(JNIEnv* e, jobject t) {
    return (g_loaded && g_fn.nativeVersion) ? g_fn.nativeVersion(e, t) : e->NewStringUTF("unavailable");
}

extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeIsFp16Supported(JNIEnv* e, jobject t) {
    return (g_loaded && g_fn.isFramegenFp16Supported) ? g_fn.isFramegenFp16Supported(e, t) : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeIsNpuAvailable(JNIEnv* e, jobject t) {
    return (g_loaded && g_fn.isNpuAvailable) ? g_fn.isNpuAvailable(e, t) : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeInitContext(
    JNIEnv* e, jobject t,
    jobject inSurface, jobject outSurface,
    jint multiplier, jfloat flowScale,
    jboolean perfMode, jboolean hdrMode, jboolean antiArtifacts,
    jint width, jint height)
{
    if (!g_loaded || !g_fn.initContext) { LOGE("initContext: not loaded"); return -1; }
    LOGI("initContext %dx%d mult=%d flow=%.2f perf=%d hdr=%d", width, height, multiplier, flowScale, perfMode, hdrMode);
    return g_fn.initContext(e, t, inSurface, outSurface, multiplier, flowScale, perfMode, hdrMode, antiArtifacts, width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeDestroyContext(JNIEnv* e, jobject t) {
    if (g_loaded && g_fn.destroyContext) { g_fn.destroyContext(e, t); LOGI("context destroyed"); }
}

extern "C" JNIEXPORT void JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeSetOutputSurface(JNIEnv* e, jobject t, jobject s) {
    if (g_loaded && g_fn.setOutputSurface) g_fn.setOutputSurface(e, t, s);
}

extern "C" JNIEXPORT jint JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativePushFrame(JNIEnv* e, jobject t, jobject ahb) {
    if (!g_loaded || !g_fn.pushFrame) return -1;
    return g_fn.pushFrame(e, t, ahb);
}

extern "C" JNIEXPORT jstring JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeExtractShaders(
    JNIEnv* e, jobject t, jstring dllPath, jstring outDir)
{
    if (!g_loaded || !g_fn.extractShaders)
        return e->NewStringUTF("{\"error\":\"not available\"}");
    return g_fn.extractShaders(e, t, dllPath, outDir);
}

extern "C" JNIEXPORT jlong JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeGetPostedFrameCount(JNIEnv* e, jobject t) {
    return (g_loaded && g_fn.getPostedFrameCount) ? g_fn.getPostedFrameCount(e, t) : 0L;
}

extern "C" JNIEXPORT jlong JNICALL
Java_app_marlboroadvance_mpvex_domain_lsfg_NativeLsfgEngine_nativeGetGeneratedFrameCount(JNIEnv* e, jobject t) {
    return (g_loaded && g_fn.getGeneratedFrameCount) ? g_fn.getGeneratedFrameCount(e, t) : 0L;
}
