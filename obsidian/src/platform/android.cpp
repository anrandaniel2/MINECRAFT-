#include <obsidian/render/vulkan.hpp>
#include <obsidian/ui/theme.hpp>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <jni.h>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <string>

namespace {
std::mutex lock;
std::unique_ptr<obsidian::render::Renderer> renderer;
ANativeWindow* window{};
int width{1280}, height{720};
void log(const char* message) {
    __android_log_print(ANDROID_LOG_ERROR, "OBSIDIAN", "%s", message);
}
} // namespace
extern "C" JNIEXPORT void JNICALL Java_obsidian_Obsidian_nativeAssets(JNIEnv* env, jclass,
                                                                      jstring root) {
    const char* path = env->GetStringUTFChars(root, nullptr);
    if (path) {
        setenv("OBSIDIAN_ASSETS", path, 1);
        env->ReleaseStringUTFChars(root, path);
    }
}
extern "C" JNIEXPORT jstring JNICALL Java_obsidian_Obsidian_nativeSurface(JNIEnv* env, jclass,
                                                                          jobject surface, jint w,
                                                                          jint h) {
    std::lock_guard guard(lock);
    if (surface && (w <= 0 || h <= 0))
        return nullptr;
    if (!surface) {
        if (renderer)
            renderer->set_surface(nullptr);
        if (window)
            ANativeWindow_release(window);
        window = nullptr;
        return nullptr;
    }
    auto next = ANativeWindow_fromSurface(env, surface);
    if (!next)
        return env->NewStringUTF("Android surface is not available");
    if (next == window && width == w && height == h) {
        ANativeWindow_release(next);
        return nullptr;
    }
    if (renderer)
        renderer->set_surface(nullptr);
    if (window)
        ANativeWindow_release(window);
    window = next;
    width = w;
    height = h;
    try {
        if (!renderer)
            renderer = std::make_unique<obsidian::render::Renderer>(obsidian::render::Options{
                static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)});
        else
            renderer->resize(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        renderer->set_surface(window);
    } catch (const std::exception& e) {
        log(e.what());
        return env->NewStringUTF(e.what());
    }
    return nullptr;
}
extern "C" JNIEXPORT void JNICALL Java_obsidian_Obsidian_nativeDraw(JNIEnv*, jclass) {
    std::lock_guard guard(lock);
    if (renderer && window)
        try {
            renderer->present(obsidian::ui::home(float(width), float(height)));
        } catch (const std::exception& e) {
            log(e.what());
        }
}
extern "C" JNIEXPORT void JNICALL Java_obsidian_Obsidian_nativeDestroy(JNIEnv*, jclass) {
    std::lock_guard guard(lock);
    renderer.reset();
    if (window)
        ANativeWindow_release(window);
    window = nullptr;
}
extern "C" JNIEXPORT void JNICALL Java_obsidian_Obsidian_nativeTouch(JNIEnv*, jclass, jfloat x,
                                                                     jfloat y) {
    std::lock_guard guard(lock);
    auto action = obsidian::ui::hit(obsidian::ui::home(float(width), float(height)), x, y);
    if (!action.empty())
        __android_log_print(ANDROID_LOG_INFO, "OBSIDIAN", "home action: %s", action.c_str());
}
