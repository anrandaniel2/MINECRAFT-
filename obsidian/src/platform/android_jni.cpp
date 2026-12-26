// The Java shell's native half: the natives the activities call, and the calls they answer.
//
// The APK keeps the reference client's Java activities (the launcher's setup screen and the game
// activity) because they own what only Java can do: unzipping the shipped resources, drawing the
// startup screen before the first frame, immersive mode, crash dialogs. Their native side is this
// file. Two directions matter:
//
//   Java -> native  `BootstrapActivity.prepare` hands the engine its directories; the mouse and
//                   keyboard natives latch hardware ingress for the frame loop.
//   native -> Java  `CinnabarActivity.startupProgress`/`startupFailed` retire or explain the
//                   startup overlay. Without them the overlay would cover a running game forever.
//
// Only compiled on Android; the desktop build uses the headless loop instead.
#include "obsidian/platform/android.hpp"

#if defined(__ANDROID__)

#include <android/native_activity.h>
#include <jni.h>

#include <cstdio>
#include <mutex>
#include <string>

#include "obsidian/base/log.hpp"

// The Java package of the activities, passed by packaging/android/build-apk.sh from runtime.json.
#ifndef OBSIDIAN_ANDROID_JAVA_PREFIX
#define OBSIDIAN_ANDROID_JAVA_PREFIX "app/cinnabar/client"
#endif

namespace obsidian::platform::android {
namespace {

JavaVM* g_vm = nullptr;
jobject g_activity = nullptr;  // global reference to the running CinnabarActivity instance
std::mutex g_activity_mutex;

// Attaches the calling thread to the VM for the length of one upcall. The engine runs on a thread
// the VM has never seen, so every upcall has to attach; the calls are rare (startup and failures).
class ScopedEnv {
public:
    ScopedEnv() {
        if (g_vm == nullptr) {
            return;
        }
        void* existing = nullptr;
        if (g_vm->GetEnv(&existing, JNI_VERSION_1_6) == JNI_EDETACHED) {
            if (g_vm->AttachCurrentThread(&env_, nullptr) != JNI_OK) {
                env_ = nullptr;
                return;
            }
            attached_ = true;
        } else {
            env_ = static_cast<JNIEnv*>(existing);
        }
    }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

    ~ScopedEnv() {
        if (attached_ && g_vm != nullptr) {
            (void)g_vm->DetachCurrentThread();
        }
    }

    [[nodiscard]] JNIEnv* env() const noexcept { return env_; }

private:
    JNIEnv* env_ = nullptr;
    bool attached_ = false;
};

std::string to_utf8(JNIEnv* env, jstring value) {
    if (value == nullptr) {
        return {};
    }
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) {
        return {};
    }
    std::string text{chars};
    env->ReleaseStringUTFChars(value, chars);
    return text;
}

// Calls a String-taking method on the activity, if the activity and the method are both there.
void call_activity_string(const char* name, const std::string& argument) {
    if (g_vm == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> guard{g_activity_mutex};
    if (g_activity == nullptr) {
        return;
    }
    ScopedEnv scoped;
    JNIEnv* env = scoped.env();
    if (env == nullptr) {
        return;
    }
    jclass activity_class = env->GetObjectClass(g_activity);
    if (activity_class == nullptr) {
        env->ExceptionClear();
        return;
    }
    const jmethodID method =
        env->GetMethodID(activity_class, name, "(Ljava/lang/String;J)V");
    if (method != nullptr) {
        const jmethodID generation_mid =
            env->GetMethodID(activity_class, "startupGeneration", "()J");
        const jlong generation =
            generation_mid != nullptr ? env->CallLongMethod(g_activity, generation_mid) : 0;
        jstring message = env->NewStringUTF(argument.c_str());
        if (message != nullptr) {
            env->CallVoidMethod(g_activity, method, message, generation);
            env->DeleteLocalRef(message);
        }
    }
    // A missing method or a throwing activity must not take the frame loop down with it.
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        OBS_WARN("android", "activity call '%s' failed", name);
    }
    env->DeleteLocalRef(activity_class);
}

// --- BootstrapActivity ---------------------------------------------------------------

// Runs on the setup worker thread. A null return means "the game can start"; the Java side has
// already unpacked the shipped resources into the files directory by this point.
jstring bootstrap_prepare(JNIEnv* env, jclass /*activity*/, jstring files, jstring native_library,
                          jlong attempt) {
    set_app_dirs(to_utf8(env, files), to_utf8(env, native_library));
    OBS_INFO("android", "setup ready (attempt %lld): files=%s libs=%s",
             static_cast<long long>(attempt), files_dir().c_str(), native_library_dir().c_str());
    return nullptr;
}

void bootstrap_cancel(JNIEnv* /*env*/, jclass /*activity*/, jlong /*attempt*/) {}

// --- CinnabarActivity hardware ingress ------------------------------------------------

void on_device_state_change(JNIEnv* /*env*/, jclass /*activity*/, jint mice, jint keyboards) {
    latch_device_counts(mice, keyboards);
}

void on_mouse_motion(JNIEnv* /*env*/, jclass /*activity*/, jfloat dx, jfloat dy) {
    latch_mouse_motion(dx, dy);
}

void on_mouse_button(JNIEnv* /*env*/, jclass /*activity*/, jint mask, jboolean pressed,
                     jint /*meta*/) {
    latch_mouse_button(mask, pressed == JNI_TRUE);
}

void on_mouse_scroll(JNIEnv* /*env*/, jclass /*activity*/, jfloat vscroll, jfloat hscroll) {
    latch_mouse_scroll(vscroll, hscroll);
}

void on_mouse_cursor(JNIEnv* /*env*/, jclass /*activity*/, jfloat x, jfloat y) {
    latch_mouse_cursor(x, y);
}

void on_pointer_capture(JNIEnv* /*env*/, jclass /*activity*/, jboolean has_capture) {
    latch_pointer_capture(has_capture == JNI_TRUE);
}

bool register_on(JNIEnv* env, const char* class_name, const JNINativeMethod* methods,
                 jint count) {
    jclass local = env->FindClass(class_name);
    if (local == nullptr) {
        env->ExceptionClear();
        OBS_WARN("android", "class %s not found; its natives stay unbound", class_name);
        return false;
    }
    const jint result = env->RegisterNatives(local, methods, count);
    env->DeleteLocalRef(local);
    if (result != JNI_OK) {
        env->ExceptionClear();
        OBS_WARN("android", "cannot register natives on %s", class_name);
        return false;
    }
    return true;
}

}  // namespace

void jni_attach(void* native_activity) {
    auto* activity = static_cast<ANativeActivity*>(native_activity);
    if (activity == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> guard{g_activity_mutex};
    g_vm = activity->vm;
    if (g_activity != nullptr) {
        ScopedEnv scoped;
        if (scoped.env() != nullptr) {
            scoped.env()->DeleteGlobalRef(g_activity);
        }
        g_activity = nullptr;
    }
    if (activity->clazz != nullptr && g_vm != nullptr) {
        ScopedEnv scoped;
        if (JNIEnv* env = scoped.env(); env != nullptr) {
            g_activity = env->NewGlobalRef(activity->clazz);
        }
    }
    OBS_INFO("android", "activity attached to the engine");
}

void report_ready() {
    // The overlay retires on this message and never comes back for this activity instance.
    call_activity_string("startupProgress", R"({"kind":"ready"})");
}

void report_failure(const std::string& message) {
    call_activity_string("startupFailed", message);
}

// Exported under the plain C name Android looks for. Defined inside the namespace so it can reach
// the file-scope state above; `extern "C"` keeps the symbol unmangled.
extern "C" __attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM* vm, void* /*reserved*/) {
    g_vm = vm;
    void* raw_env = nullptr;
    if (vm->GetEnv(&raw_env, JNI_VERSION_1_6) != JNI_OK || raw_env == nullptr) {
        std::fputs("obsidian: JNI_OnLoad cannot reach the VM environment\n", stderr);
        return JNI_ERR;
    }
    auto* env = static_cast<JNIEnv*>(raw_env);

    char bootstrap_class[256];
    char game_class[256];
    std::snprintf(bootstrap_class, sizeof(bootstrap_class), "%s/BootstrapActivity",
                  OBSIDIAN_ANDROID_JAVA_PREFIX);
    std::snprintf(game_class, sizeof(game_class), "%s/CinnabarActivity",
                  OBSIDIAN_ANDROID_JAVA_PREFIX);

    const JNINativeMethod bootstrap_methods[] = {
        {const_cast<char*>("prepare"),
         const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;"),
         reinterpret_cast<void*>(&bootstrap_prepare)},
        {const_cast<char*>("cancel"), const_cast<char*>("(J)V"),
         reinterpret_cast<void*>(&bootstrap_cancel)},
    };
    static_cast<void>(register_on(env, bootstrap_class, bootstrap_methods,
                                  static_cast<jint>(sizeof(bootstrap_methods) /
                                                    sizeof(bootstrap_methods[0]))));

    // These exist so a device with a mouse and keyboard does not crash on its first event; the
    // frame loop folds them into the platform event queue. Losing them keeps touch input working.
    const JNINativeMethod game_methods[] = {
        {const_cast<char*>("nativeOnDeviceStateChange"), const_cast<char*>("(II)V"),
         reinterpret_cast<void*>(&on_device_state_change)},
        {const_cast<char*>("nativeOnMouseMotion"), const_cast<char*>("(FF)V"),
         reinterpret_cast<void*>(&on_mouse_motion)},
        {const_cast<char*>("nativeOnMouseButton"), const_cast<char*>("(IZI)V"),
         reinterpret_cast<void*>(&on_mouse_button)},
        {const_cast<char*>("nativeOnMouseScroll"), const_cast<char*>("(FF)V"),
         reinterpret_cast<void*>(&on_mouse_scroll)},
        {const_cast<char*>("nativeOnMouseCursor"), const_cast<char*>("(FF)V"),
         reinterpret_cast<void*>(&on_mouse_cursor)},
        {const_cast<char*>("nativeOnPointerCaptureChange"), const_cast<char*>("(Z)V"),
         reinterpret_cast<void*>(&on_pointer_capture)},
    };
    static_cast<void>(register_on(env, game_class, game_methods,
                                  static_cast<jint>(sizeof(game_methods) /
                                                    sizeof(game_methods[0]))));

    OBS_INFO("android", "JNI natives registered");
    return JNI_VERSION_1_6;
}

}  // namespace obsidian::platform::android

#endif  // __ANDROID__
