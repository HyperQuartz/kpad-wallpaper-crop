#include <android/log.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "zygisk.hpp"

#define LOG_TAG "KPAD_WP"

namespace {

void logi(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void logi(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    __android_log_write(ANDROID_LOG_INFO, LOG_TAG, buf);
}

std::string read_cmdline() {
    char buf[256] = {};
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return {};
    return std::string(buf);
}

struct CropConfig {
    int en = 1;
    int native = 1;
    int cache = 1;
    int sync_ms = 80;
    float pfx = 0.50f;
    float pfy = 0.50f;
    float pzoom = 1.00f;
    float lfx = 0.50f;
    float lfy = 0.50f;
    float lzoom = 1.00f;
    int log = 0;
};

int prop_int(const char *name, int def) {
    char buf[PROP_VALUE_MAX] = {};
    if (__system_property_get(name, buf) <= 0) return def;
    char *end = nullptr;
    long v = strtol(buf, &end, 10);
    return (end != buf) ? static_cast<int>(v) : def;
}

float prop_float(const char *name, float def) {
    char buf[PROP_VALUE_MAX] = {};
    if (__system_property_get(name, buf) <= 0) return def;
    char *end = nullptr;
    float v = strtof(buf, &end);
    return (end != buf && std::isfinite(v)) ? v : def;
}

int prop_int_cfg(const char *dbg, const char *persist, int def) {
    char buf[PROP_VALUE_MAX] = {};
    if (__system_property_get(dbg, buf) > 0) {
        char *end = nullptr;
        long v = strtol(buf, &end, 10);
        if (end != buf) return static_cast<int>(v);
    }
    return persist ? prop_int(persist, def) : def;
}

float prop_float_cfg(const char *dbg, const char *persist, float def) {
    char buf[PROP_VALUE_MAX] = {};
    if (__system_property_get(dbg, buf) > 0) {
        char *end = nullptr;
        float v = strtof(buf, &end);
        if (end != buf && std::isfinite(v)) return v;
    }
    return persist ? prop_float(persist, def) : def;
}

std::mutex g_cfg_mu;
std::atomic<uint32_t> g_last_serial{UINT32_MAX};
CropConfig g_cfg{};

CropConfig get_config() {
    uint32_t serial = __system_property_area_serial();
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    if (serial != g_last_serial.load(std::memory_order_relaxed)) {
        const int suite_en = prop_int_cfg("debug.kpad.suite.en", "persist.kpad.suite.en", 1);
        g_cfg.en = (suite_en != 0) ? prop_int_cfg("debug.kpad.wp.en", "persist.kpad.wp.en", 1) : 0;
        g_cfg.native = prop_int_cfg("debug.kpad.wp.native", "persist.kpad.wp.native", 1);
        g_cfg.cache = prop_int_cfg("debug.kpad.wp.cache", "persist.kpad.wp.cache", 1);
        g_cfg.sync_ms = std::clamp(
            prop_int_cfg("debug.kpad.wp.sync_ms", "persist.kpad.wp.sync_ms", 80), 0, 200);
        g_cfg.pfx = std::clamp(
            prop_float_cfg("debug.kpad.wp.pfx", "persist.kpad.wp.pfx", 0.50f), 0.0f, 1.0f);
        g_cfg.pfy = std::clamp(
            prop_float_cfg("debug.kpad.wp.pfy", "persist.kpad.wp.pfy", 0.50f), 0.0f, 1.0f);
        g_cfg.pzoom = std::clamp(
            prop_float_cfg("debug.kpad.wp.pzoom", "persist.kpad.wp.pzoom", 1.00f), 1.0f, 3.0f);
        g_cfg.lfx = std::clamp(
            prop_float_cfg("debug.kpad.wp.lfx", "persist.kpad.wp.lfx", 0.50f), 0.0f, 1.0f);
        g_cfg.lfy = std::clamp(
            prop_float_cfg("debug.kpad.wp.lfy", "persist.kpad.wp.lfy", 0.50f), 0.0f, 1.0f);
        g_cfg.lzoom = std::clamp(
            prop_float_cfg("debug.kpad.wp.lzoom", "persist.kpad.wp.lzoom", 1.00f), 1.0f, 3.0f);
        g_cfg.log = prop_int_cfg("debug.kpad.wp.log", "persist.kpad.wp.log", 0);
        g_last_serial.store(serial, std::memory_order_relaxed);
    }
    return g_cfg;
}

// ---------------------------------------------------------------------------
// Layer 1: Zero WallpaperConfig static int fields inside com.miui.miwallpaper
// ---------------------------------------------------------------------------
std::atomic<bool> g_config_patched{false};
std::atomic<bool> g_patching{false};

jobject get_app_classloader(JNIEnv *env) {
    jclass at_cls = env->FindClass("android/app/ActivityThread");
    if (!at_cls || env->ExceptionCheck()) return nullptr;
    jmethodID cur_app_mid =
        env->GetStaticMethodID(at_cls, "currentApplication", "()Landroid/app/Application;");
    if (!cur_app_mid || env->ExceptionCheck()) return nullptr;
    jobject app = env->CallStaticObjectMethod(at_cls, cur_app_mid);
    if (!app || env->ExceptionCheck()) return nullptr;
    jclass app_cls = env->GetObjectClass(app);
    jmethodID get_cl_mid =
        env->GetMethodID(app_cls, "getClassLoader", "()Ljava/lang/ClassLoader;");
    if (!get_cl_mid || env->ExceptionCheck()) return nullptr;
    jobject cl = env->CallObjectMethod(app, get_cl_mid);
    return (!env->ExceptionCheck()) ? cl : nullptr;
}

bool patch_wallpaper_config(JNIEnv *env) {
    if (!env) return false;
    if (env->PushLocalFrame(32) < 0) return false;

    bool ok = false;
    auto bail = [&]() {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
        return ok;
    };

    jobject cl = get_app_classloader(env);
    if (!cl) return bail();

    jclass cl_cls = env->GetObjectClass(cl);
    jmethodID load_cls_mid =
        env->GetMethodID(cl_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (!load_cls_mid || env->ExceptionCheck()) return bail();

    jstring cfg_name = env->NewStringUTF("com.miui.miwallpaper.utils.WallpaperConfig");
    auto wp_cfg_cls = reinterpret_cast<jclass>(env->CallObjectMethod(cl, load_cls_mid, cfg_name));
    if (!wp_cfg_cls || env->ExceptionCheck()) return bail();

    jclass cls_cls = env->FindClass("java/lang/Class");
    jmethodID get_fields_mid =
        env->GetMethodID(cls_cls, "getDeclaredFields", "()[Ljava/lang/reflect/Field;");
    jmethodID cls_get_name_mid = env->GetMethodID(cls_cls, "getName", "()Ljava/lang/String;");
    jclass mod_cls = env->FindClass("java/lang/reflect/Modifier");
    jmethodID is_static_mid = env->GetStaticMethodID(mod_cls, "isStatic", "(I)Z");

    jclass field_cls = env->FindClass("java/lang/reflect/Field");
    jmethodID f_mods_mid = env->GetMethodID(field_cls, "getModifiers", "()I");
    jmethodID f_type_mid = env->GetMethodID(field_cls, "getType", "()Ljava/lang/Class;");
    jmethodID f_name_mid = env->GetMethodID(field_cls, "getName", "()Ljava/lang/String;");
    jmethodID f_acc_mid = env->GetMethodID(field_cls, "setAccessible", "(Z)V");
    jmethodID f_get_int_mid = env->GetMethodID(field_cls, "getInt", "(Ljava/lang/Object;)I");
    jmethodID f_set_int_mid = env->GetMethodID(field_cls, "setInt", "(Ljava/lang/Object;I)V");

    if (!get_fields_mid || !cls_get_name_mid || !is_static_mid || !f_mods_mid || !f_type_mid ||
        !f_name_mid || !f_acc_mid || !f_get_int_mid || !f_set_int_mid || env->ExceptionCheck()) {
        return bail();
    }

    auto fields = reinterpret_cast<jobjectArray>(env->CallObjectMethod(wp_cfg_cls, get_fields_mid));
    if (!fields || env->ExceptionCheck()) return bail();

    const jsize n = env->GetArrayLength(fields);
    int zeroed = 0;
    for (jsize i = 0; i < n; ++i) {
        jobject f = env->GetObjectArrayElement(fields, i);
        if (!f) continue;

        jint mods = env->CallIntMethod(f, f_mods_mid);
        if (!env->CallStaticBooleanMethod(mod_cls, is_static_mid, mods)) {
            env->DeleteLocalRef(f);
            continue;
        }

        jobject f_type = env->CallObjectMethod(f, f_type_mid);
        auto type_str = reinterpret_cast<jstring>(env->CallObjectMethod(f_type, cls_get_name_mid));
        const char *type_utf = type_str ? env->GetStringUTFChars(type_str, nullptr) : nullptr;
        bool is_int = (type_utf && strcmp(type_utf, "int") == 0);
        if (type_utf) env->ReleaseStringUTFChars(type_str, type_utf);
        if (type_str) env->DeleteLocalRef(type_str);
        if (f_type) env->DeleteLocalRef(f_type);

        if (!is_int) {
            env->DeleteLocalRef(f);
            continue;
        }

        env->CallVoidMethod(f, f_acc_mid, JNI_TRUE);
        jint val = env->CallIntMethod(f, f_get_int_mid, nullptr);

        auto f_name = reinterpret_cast<jstring>(env->CallObjectMethod(f, f_name_mid));
        const char *name_utf = f_name ? env->GetStringUTFChars(f_name, nullptr) : nullptr;
        if (val >= 1) {
            env->CallVoidMethod(f, f_set_int_mid, nullptr, 0);
            logi("WallpaperConfig.%s: %d -> 0", name_utf ? name_utf : "?", val);
            ++zeroed;
        } else {
            logi("WallpaperConfig.%s already %d", name_utf ? name_utf : "?", val);
        }
        if (name_utf) env->ReleaseStringUTFChars(f_name, name_utf);
        if (f_name) env->DeleteLocalRef(f_name);
        env->DeleteLocalRef(f);
        if (env->ExceptionCheck()) return bail();
    }

    ok = true;
    logi("WallpaperConfig patch complete (fields=%d, zeroed=%d)", static_cast<int>(n), zeroed);
    return bail();
}

// ---------------------------------------------------------------------------
// Optimization 1: Warm ImageWpCacheManager BitmapRef cache across 500ms clear
// ---------------------------------------------------------------------------
struct CacheJni {
    bool ready = false;
    bool failed = false;
    jobject mgr = nullptr;
    jobject sparse_array = nullptr;
    jmethodID sa_get = nullptr;
    jmethodID list_is_empty = nullptr;
    jmethodID list_get_last = nullptr;
    jmethodID list_add = nullptr;
    jmethodID ref_get_bitmap = nullptr;
    jmethodID bmp_is_recycled = nullptr;
};

std::mutex g_cache_mu;
CacheJni g_cache_jni{};
jobject g_cached_bmp_ref[4] = {};
bool g_logged_save[4] = {};
bool g_logged_restore[4] = {};

bool ensure_cache_jni(JNIEnv *env) {
    if (g_cache_jni.ready) return true;
    if (g_cache_jni.failed) return false;
    if (env->PushLocalFrame(32) < 0) return false;

    auto fail = [&]() {
        if (env->ExceptionCheck()) env->ExceptionClear();
        g_cache_jni.failed = true;
        env->PopLocalFrame(nullptr);
        return false;
    };

    jobject cl = get_app_classloader(env);
    if (!cl) return fail();

    jclass cl_cls = env->GetObjectClass(cl);
    jmethodID load_cls =
        env->GetMethodID(cl_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (!load_cls || env->ExceptionCheck()) return fail();

    jstring mgr_name = env->NewStringUTF("com.miui.miwallpaper.utils.ImageWpCacheManager");
    auto mgr_cls = reinterpret_cast<jclass>(env->CallObjectMethod(cl, load_cls, mgr_name));
    if (!mgr_cls || env->ExceptionCheck()) return fail();

    jmethodID get_inst = env->GetStaticMethodID(
        mgr_cls, "a", "()Lcom/miui/miwallpaper/utils/ImageWpCacheManager;");
    if (!get_inst || env->ExceptionCheck()) return fail();
    jobject mgr = env->CallStaticObjectMethod(mgr_cls, get_inst);
    if (!mgr || env->ExceptionCheck()) return fail();

    jclass cls_cls = env->FindClass("java/lang/Class");
    jmethodID get_fields =
        env->GetMethodID(cls_cls, "getDeclaredFields", "()[Ljava/lang/reflect/Field;");
    jmethodID cls_name = env->GetMethodID(cls_cls, "getName", "()Ljava/lang/String;");
    jclass field_cls = env->FindClass("java/lang/reflect/Field");
    jmethodID f_type = env->GetMethodID(field_cls, "getType", "()Ljava/lang/Class;");
    jmethodID f_acc = env->GetMethodID(field_cls, "setAccessible", "(Z)V");
    jmethodID f_get = env->GetMethodID(field_cls, "get", "(Ljava/lang/Object;)Ljava/lang/Object;");
    if (!get_fields || !cls_name || !f_type || !f_acc || !f_get || env->ExceptionCheck()) {
        return fail();
    }

    auto fields = reinterpret_cast<jobjectArray>(env->CallObjectMethod(mgr_cls, get_fields));
    if (!fields || env->ExceptionCheck()) return fail();
    jobject sa_obj = nullptr;
    const jsize nf = env->GetArrayLength(fields);
    for (jsize i = 0; i < nf; ++i) {
        jobject f = env->GetObjectArrayElement(fields, i);
        if (!f) continue;
        jobject ft = env->CallObjectMethod(f, f_type);
        auto ts = reinterpret_cast<jstring>(env->CallObjectMethod(ft, cls_name));
        const char *tu = ts ? env->GetStringUTFChars(ts, nullptr) : nullptr;
        bool is_sa = (tu && strcmp(tu, "android.util.SparseArray") == 0);
        if (tu) env->ReleaseStringUTFChars(ts, tu);
        if (ts) env->DeleteLocalRef(ts);
        if (ft) env->DeleteLocalRef(ft);
        if (is_sa) {
            env->CallVoidMethod(f, f_acc, JNI_TRUE);
            sa_obj = env->CallObjectMethod(f, f_get, mgr);
            env->DeleteLocalRef(f);
            break;
        }
        env->DeleteLocalRef(f);
    }
    if (!sa_obj || env->ExceptionCheck()) return fail();

    jclass sa_cls = env->FindClass("android/util/SparseArray");
    jclass list_cls = env->FindClass("java/util/LinkedList");
    jclass bmp_cls = env->FindClass("android/graphics/Bitmap");
    jstring ref_name = env->NewStringUTF("com.miui.miwallpaper.BitmapRef");
    auto ref_cls = reinterpret_cast<jclass>(env->CallObjectMethod(cl, load_cls, ref_name));
    if (!sa_cls || !list_cls || !bmp_cls || !ref_cls || env->ExceptionCheck()) return fail();

    g_cache_jni.sa_get = env->GetMethodID(sa_cls, "get", "(I)Ljava/lang/Object;");
    g_cache_jni.list_is_empty = env->GetMethodID(list_cls, "isEmpty", "()Z");
    g_cache_jni.list_get_last = env->GetMethodID(list_cls, "getLast", "()Ljava/lang/Object;");
    g_cache_jni.list_add = env->GetMethodID(list_cls, "add", "(Ljava/lang/Object;)Z");
    g_cache_jni.ref_get_bitmap =
        env->GetMethodID(ref_cls, "getBitmap", "()Landroid/graphics/Bitmap;");
    g_cache_jni.bmp_is_recycled = env->GetMethodID(bmp_cls, "isRecycled", "()Z");

    if (!g_cache_jni.sa_get || !g_cache_jni.list_is_empty || !g_cache_jni.list_get_last ||
        !g_cache_jni.list_add || !g_cache_jni.ref_get_bitmap || !g_cache_jni.bmp_is_recycled ||
        env->ExceptionCheck()) {
        return fail();
    }

    g_cache_jni.mgr = env->NewGlobalRef(mgr);
    g_cache_jni.sparse_array = env->NewGlobalRef(sa_obj);
    g_cache_jni.ready = true;
    env->PopLocalFrame(nullptr);
    logi("ImageWpCacheManager JNI ready");
    return true;
}

void handle_cache_log(JNIEnv *env, const char *msg_utf) {
    if (!msg_utf) return;
    int action = 0;  // 1=update, 2=release, 3=recycle
    int which = 0;
    if (sscanf(msg_utf, "update: %d|", &which) == 1) {
        action = 1;
    } else if (sscanf(msg_utf, "release: %d", &which) == 1) {
        action = 2;
    } else if (sscanf(msg_utf, "recycle: %d|", &which) == 1) {
        action = 3;
    } else {
        return;
    }
    if (which < 1 || which > 2) return;

    std::lock_guard<std::mutex> lk(g_cache_mu);
    if (action == 3) {
        if (g_cached_bmp_ref[which]) {
            env->DeleteGlobalRef(g_cached_bmp_ref[which]);
            g_cached_bmp_ref[which] = nullptr;
            logi("cache cleared on recycle which=%d", which);
        }
        return;
    }

    if (get_config().cache == 0) return;
    if (!ensure_cache_jni(env)) return;
    if (env->PushLocalFrame(16) < 0) return;

    jobject list_obj = env->CallObjectMethod(g_cache_jni.sparse_array, g_cache_jni.sa_get, which);
    if (list_obj && !env->ExceptionCheck()) {
        if (action == 1) {
            jboolean empty = env->CallBooleanMethod(list_obj, g_cache_jni.list_is_empty);
            if (!empty && !env->ExceptionCheck()) {
                jobject ref = env->CallObjectMethod(list_obj, g_cache_jni.list_get_last);
                if (ref && !env->ExceptionCheck()) {
                    if (g_cached_bmp_ref[which]) {
                        env->DeleteGlobalRef(g_cached_bmp_ref[which]);
                    }
                    g_cached_bmp_ref[which] = env->NewGlobalRef(ref);
                    if (!g_logged_save[which] || get_config().log != 0) {
                        g_logged_save[which] = true;
                        logi("cache saved warm BitmapRef which=%d", which);
                    }
                }
            }
        } else if (action == 2 && g_cached_bmp_ref[which] != nullptr) {
            jboolean empty = env->CallBooleanMethod(list_obj, g_cache_jni.list_is_empty);
            if (empty && !env->ExceptionCheck()) {
                jobject bmp = env->CallObjectMethod(g_cached_bmp_ref[which],
                                                    g_cache_jni.ref_get_bitmap);
                jboolean recycled = JNI_TRUE;
                if (bmp && !env->ExceptionCheck()) {
                    recycled = env->CallBooleanMethod(bmp, g_cache_jni.bmp_is_recycled);
                }
                if (bmp && !recycled && !env->ExceptionCheck()) {
                    env->CallBooleanMethod(list_obj, g_cache_jni.list_add,
                                           g_cached_bmp_ref[which]);
                    if (!g_logged_restore[which] || get_config().log != 0) {
                        g_logged_restore[which] = true;
                        logi("cache restored warm BitmapRef which=%d", which);
                    }
                } else {
                    env->DeleteGlobalRef(g_cached_bmp_ref[which]);
                    g_cached_bmp_ref[which] = nullptr;
                }
            }
        }
    }

    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
}

// ---------------------------------------------------------------------------
// Optimization 2: Sync finishDrawing barrier (eglSwapBuffers + transactNative)
// ---------------------------------------------------------------------------
using PFN_eglSwapBuffers = uint32_t (*)(void *dpy, void *surface);
using PFN_transactNative = jboolean (*)(JNIEnv *, jobject, jint, jobject, jobject, jint);

PFN_eglSwapBuffers orig_eglSwapBuffers = nullptr;
PFN_transactNative orig_transactNative = nullptr;

std::mutex g_swap_mu;
std::condition_variable g_swap_cv;
uint64_t g_swap_seq = 0;
uint64_t g_wait_target_seq = 0;
std::atomic<pid_t> g_wait_tid{0};
std::atomic<bool> g_wait_pending{false};

uint32_t hook_eglSwapBuffers(void *dpy, void *surface) {
    uint32_t ret = orig_eglSwapBuffers(dpy, surface);
    {
        std::lock_guard<std::mutex> lk(g_swap_mu);
        ++g_swap_seq;
    }
    g_swap_cv.notify_all();
    return ret;
}

int64_t monotonic_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

jboolean hook_transactNative(JNIEnv *env, jobject thiz, jint code, jobject data, jobject reply,
                             jint flags) {
    if (__builtin_expect(g_wait_pending.load(std::memory_order_acquire), 0) &&
        gettid() == g_wait_tid.load(std::memory_order_relaxed) &&
        g_wait_pending.exchange(false, std::memory_order_acq_rel)) {
        const int timeout_ms = get_config().sync_ms;
        if (timeout_ms > 0) {
            const int64_t t0 = monotonic_ms();
            bool hit = false;
            uint64_t cur_seq = 0;
            {
                std::unique_lock<std::mutex> lk(g_swap_mu);
                const uint64_t target = g_wait_target_seq;
                hit = g_swap_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                                         [&]() { return g_swap_seq >= target; });
                cur_seq = g_swap_seq;
            }
            const int64_t dt = monotonic_ms() - t0;
            logi("sync finishDrawing waited=%lldms hit=%d seq=%llu",
                 static_cast<long long>(dt), hit ? 1 : 0,
                 static_cast<unsigned long long>(cur_seq));
        }
    }
    return orig_transactNative(env, thiz, code, data, reply, flags);
}

using PFN_println_native = jint (*)(JNIEnv *, jclass, jint, jint, jstring, jstring);
PFN_println_native orig_println_native = nullptr;

jint hook_println_native(JNIEnv *env, jclass clazz, jint bufID, jint prio, jstring tag,
                         jstring msg) {
    if (tag != nullptr) {
        const char *tag_utf = env->GetStringUTFChars(tag, nullptr);
        if (tag_utf) {
            if (strncmp(tag_utf, "MiuiWallpaper-", 14) == 0) {
                if (!g_config_patched.load(std::memory_order_acquire) &&
                    get_config().native != 0 &&
                    strcmp(tag_utf, "MiuiWallpaper-MiWallpaperApplication") == 0 &&
                    !g_patching.exchange(true, std::memory_order_acq_rel)) {
                    if (patch_wallpaper_config(env)) {
                        g_config_patched.store(true, std::memory_order_release);
                    }
                    g_patching.store(false, std::memory_order_release);
                } else if (strcmp(tag_utf, "MiuiWallpaper-ImageWpCacheUtil") == 0 &&
                           msg != nullptr) {
                    const char *msg_utf = env->GetStringUTFChars(msg, nullptr);
                    if (msg_utf) {
                        handle_cache_log(env, msg_utf);
                        env->ReleaseStringUTFChars(msg, msg_utf);
                    }
                } else if (strcmp(tag_utf, "MiuiWallpaper-ImageWallpaper") == 0 &&
                           msg != nullptr && get_config().sync_ms > 0) {
                    const char *msg_utf = env->GetStringUTFChars(msg, nullptr);
                    if (msg_utf) {
                        if (strcmp(msg_utf, "onSurfaceRedrawNeeded") == 0) {
                            std::lock_guard<std::mutex> lk(g_swap_mu);
                            g_wait_tid.store(gettid(), std::memory_order_relaxed);
                            g_wait_target_seq = g_swap_seq + 1;
                            g_wait_pending.store(true, std::memory_order_release);
                        }
                        env->ReleaseStringUTFChars(msg, msg_utf);
                    }
                }
            }
            env->ReleaseStringUTFChars(tag, tag_utf);
        }
    }
    return orig_println_native(env, clazz, bufID, prio, tag, msg);
}

// ---------------------------------------------------------------------------
// Layer 2: Per-orientation focal point & zoom via OpenGL ES PLT hooks
// ---------------------------------------------------------------------------
using PFN_glViewport = void (*)(int32_t x, int32_t y, int32_t width, int32_t height);
using PFN_glUniformMatrix4fv = void (*)(int32_t location, int32_t count, uint8_t transpose,
                                        const float *value);

PFN_glViewport orig_glViewport = nullptr;
PFN_glUniformMatrix4fv orig_glUniformMatrix4fv = nullptr;

thread_local int32_t tl_vp_w = 0;
thread_local int32_t tl_vp_h = 0;
std::atomic<int32_t> g_last_vp_w{0};
std::atomic<int32_t> g_last_vp_h{0};

void hook_glViewport(int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width > 0 && height > 0) {
        tl_vp_w = width;
        tl_vp_h = height;
        g_last_vp_w.store(width, std::memory_order_relaxed);
        g_last_vp_h.store(height, std::memory_order_relaxed);
    }
    orig_glViewport(x, y, width, height);
}

bool is_diagonal_crop_matrix(const float *m) {
    if (m[0] < 0.99f || m[5] < 0.99f) return false;
    if (std::fabs(m[10] - 1.0f) > 1e-4f || std::fabs(m[15] - 1.0f) > 1e-4f) return false;
    constexpr int kZeroIdx[] = {1, 2, 3, 4, 6, 7, 8, 9, 11, 12, 13, 14};
    for (int idx : kZeroIdx) {
        if (std::fabs(m[idx]) > 1e-4f) return false;
    }
    return true;
}

void hook_glUniformMatrix4fv(int32_t location, int32_t count, uint8_t transpose,
                             const float *value) {
    CropConfig cfg = get_config();
    if (cfg.en != 0 && count == 1 && transpose == 0 && value != nullptr) {
        int32_t vp_w = tl_vp_w > 0 ? tl_vp_w : g_last_vp_w.load(std::memory_order_relaxed);
        int32_t vp_h = tl_vp_h > 0 ? tl_vp_h : g_last_vp_h.load(std::memory_order_relaxed);
        if (std::max(vp_w, vp_h) >= 1000 && is_diagonal_crop_matrix(value)) {
            const bool is_portrait = (vp_w < vp_h);
            const float fx = is_portrait ? cfg.pfx : cfg.lfx;
            const float fy = is_portrait ? cfg.pfy : cfg.lfy;
            const float zoom = is_portrait ? cfg.pzoom : cfg.lzoom;

            const float sx = value[0] * zoom;
            const float sy = value[5] * zoom;
            const float max_tx = std::max(0.0f, sx - 1.0f);
            const float max_ty = std::max(0.0f, sy - 1.0f);
            const float tx = std::clamp((1.0f - 2.0f * fx) * max_tx, -max_tx, max_tx);
            const float ty = std::clamp((2.0f * fy - 1.0f) * max_ty, -max_ty, max_ty);

            float mat[16];
            memcpy(mat, value, sizeof(mat));
            mat[0] = sx;
            mat[5] = sy;
            mat[12] = tx;
            mat[13] = ty;

            static std::mutex s_log_mu;
            static int32_t s_prev_w = 0, s_prev_h = 0;
            static float s_prev_fx = -1.0f, s_prev_fy = -1.0f, s_prev_zoom = -1.0f;
            bool should_log = (cfg.log != 0);
            if (!should_log) {
                std::lock_guard<std::mutex> lk(s_log_mu);
                if (vp_w != s_prev_w || vp_h != s_prev_h || fx != s_prev_fx ||
                    fy != s_prev_fy || zoom != s_prev_zoom) {
                    s_prev_w = vp_w;
                    s_prev_h = vp_h;
                    s_prev_fx = fx;
                    s_prev_fy = fy;
                    s_prev_zoom = zoom;
                    should_log = true;
                }
            }
            if (should_log) {
                logi("apply %s vp=%dx%d base=(%.3f,%.3f) f=(%.2f,%.2f) z=%.2f -> "
                     "s=(%.3f,%.3f) t=(%.3f,%.3f)",
                     is_portrait ? "PORT" : "LAND", vp_w, vp_h, value[0], value[5], fx, fy, zoom,
                     sx, sy, tx, ty);
            }

            orig_glUniformMatrix4fv(location, count, transpose, mat);
            return;
        }
    }
    orig_glUniformMatrix4fv(location, count, transpose, value);
}

bool find_map_dev_ino(const char *suffix, dev_t *out_dev, ino_t *out_ino) {
    FILE *fp = fopen("/proc/self/maps", "re");
    if (!fp) return false;
    char line[1024];
    const size_t slen = strlen(suffix);
    bool found = false;
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        unsigned long long start = 0, end = 0, offset = 0, ino = 0;
        unsigned int maj = 0, min = 0;
        char perms[8] = {};
        int path_off = 0;
        if (sscanf(line, "%llx-%llx %7s %llx %x:%x %llu %n", &start, &end, perms, &offset, &maj,
                   &min, &ino, &path_off) < 7) {
            continue;
        }
        if (path_off <= 0) continue;
        const char *path = line + path_off;
        while (*path == ' ') ++path;
        const size_t plen = strlen(path);
        if (plen >= slen && strcmp(path + (plen - slen), suffix) == 0) {
            *out_dev = makedev(maj, min);
            *out_ino = static_cast<ino_t>(ino);
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

class WallpaperCropModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, JNIEnv *env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        if (!env_ || !args || !args->nice_name) return;
        const char *name = env_->GetStringUTFChars(args->nice_name, nullptr);
        if (name) {
            pkg_ = name;
            env_->ReleaseStringUTFChars(args->nice_name, name);
        }
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs *args) override {
        (void)args;
        std::string proc = pkg_.empty() ? read_cmdline() : pkg_;
        if (proc != "com.miui.miwallpaper") {
            api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }

        CropConfig cfg = get_config();
        logi("attached to %s pid=%d (en=%d native=%d cache=%d sync_ms=%d pfx=%.2f)",
             proc.c_str(), getpid(), cfg.en, cfg.native, cfg.cache, cfg.sync_ms, cfg.pfx);

        JNINativeMethod log_methods[] = {
            {"println_native", "(IILjava/lang/String;Ljava/lang/String;)I",
             reinterpret_cast<void *>(hook_println_native)},
        };
        api_->hookJniNativeMethods(env_, "android/util/Log", log_methods, 1);
        orig_println_native = reinterpret_cast<PFN_println_native>(log_methods[0].fnPtr);

        JNINativeMethod binder_methods[] = {
            {"transactNative", "(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z",
             reinterpret_cast<void *>(hook_transactNative)},
        };
        api_->hookJniNativeMethods(env_, "android/os/BinderProxy", binder_methods, 1);
        orig_transactNative = reinterpret_cast<PFN_transactNative>(binder_methods[0].fnPtr);
        logi("JNI hooks println=%p transactNative=%p",
             reinterpret_cast<void *>(orig_println_native),
             reinterpret_cast<void *>(orig_transactNative));

        dev_t dev = 0;
        ino_t ino = 0;
        if (!find_map_dev_ino("/system/lib64/libandroid_runtime.so", &dev, &ino)) {
            logi("WARN: libandroid_runtime.so not found in /proc/self/maps");
            return;
        }

        api_->pltHookRegister(dev, ino, "glViewport", reinterpret_cast<void *>(hook_glViewport),
                              reinterpret_cast<void **>(&orig_glViewport));
        api_->pltHookRegister(dev, ino, "glUniformMatrix4fv",
                              reinterpret_cast<void *>(hook_glUniformMatrix4fv),
                              reinterpret_cast<void **>(&orig_glUniformMatrix4fv));
        api_->pltHookRegister(dev, ino, "eglSwapBuffers",
                              reinterpret_cast<void *>(hook_eglSwapBuffers),
                              reinterpret_cast<void **>(&orig_eglSwapBuffers));
        bool ok = api_->pltHookCommit();
        logi("pltHookCommit=%d dev=%u:%u ino=%llu glViewport=%p glUniformMatrix4fv=%p "
             "eglSwapBuffers=%p",
             ok ? 1 : 0, major(dev), minor(dev), static_cast<unsigned long long>(ino),
             reinterpret_cast<void *>(orig_glViewport),
             reinterpret_cast<void *>(orig_glUniformMatrix4fv),
             reinterpret_cast<void *>(orig_eglSwapBuffers));
    }

    void postServerSpecialize(const zygisk::ServerSpecializeArgs *args) override {
        (void)args;
        api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

private:
    zygisk::Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
    std::string pkg_;
};

}  // namespace

REGISTER_ZYGISK_MODULE(WallpaperCropModule)
