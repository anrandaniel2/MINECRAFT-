// Android lifecycle glue.
//
// Obsidian uses NativeActivity, not a Java activity wrapper: the surface arrives as an
// ANativeWindow and goes straight to the Vulkan swapchain. The lifecycle callbacks exist so the
// engine can release the swapchain on background and rebuild it on foreground, which is what
// Android requires and what the reference client also does.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace obsidian::platform::android {

// True on a device where a NativeActivity window is currently attached.
[[nodiscard]] bool window_attached() noexcept;
[[nodiscard]] void* current_window() noexcept;
[[nodiscard]] std::uint32_t current_width() noexcept;
[[nodiscard]] std::uint32_t current_height() noexcept;
// Blocks until a window is attached or `timeout_ms` elapses. The engine waits here before creating
// its swapchain, because the system delivers the surface after ANativeActivity_onCreate returns.
[[nodiscard]] bool wait_for_window(int timeout_ms);
// Set by onDestroy: the engine loop finishes the frame and exits.
void request_exit();
[[nodiscard]] bool exit_requested() noexcept;

// Hands the current ANativeWindow to the platform layer. Called from the lifecycle callbacks.
void attach_window(void* native_window, std::uint32_t width, std::uint32_t height);
void detach_window();

// Installs the NativeActivity callbacks. Builds that are not Android return false so the caller
// can fall back to the headless loop.
[[nodiscard]] bool install_lifecycle();

// Presents an RGBA8 frame that was drawn on the CPU straight into the attached ANativeWindow.
//
// The Vulkan backend owns its swapchain and presents itself; the reference rasteriser has no
// surface, so without this the fallback path produced frames nobody could see — the device showed
// the startup overlay, then the watchdog closed the app as "not responding". The window buffer is
// re-geometried to the frame's size, so the compositor does the upscale rather than the CPU
// copying `width * height * 4` bytes at panel resolution every frame.
[[nodiscard]] bool present_cpu_frame(const std::uint8_t* rgba, std::uint32_t width,
                                     std::uint32_t height);

// True when the OS asked the activity to pause; the main loop should stop submitting frames.
[[nodiscard]] bool paused() noexcept;

// Translates one AInputEvent into the platform event queue. Returns true when the event was
// consumed by the UI or the game; Android's default handling then skips it.
bool translate_android_input(void* input_event);

// Drains Android's AInputQueue into the platform event queue. Called once per frame, because a
// native activity only receives input events if it polls the queue itself.
void pump_input();

// ---------------------------------------------------------------------------------------------
// The Java shell: directories, startup reporting and hardware pointer ingress.
// ---------------------------------------------------------------------------------------------

// Directories the launcher activity publishes before the game activity starts. The setup step
// unpacks the shipped resources into `files_dir` itself, so the engine only has to use them.
void set_app_dirs(std::string files_dir, std::string native_library_dir);
[[nodiscard]] const std::string& files_dir();
[[nodiscard]] const std::string& native_library_dir();

// The activity draws its own startup screen over the surface until the engine says it has a
// presented frame; a failure has to be reported too, or the overlay hides the error forever.
void report_ready();
void report_failure(const std::string& message);

// Physical mouse and keyboard state reported by the activity's Java input listeners. The values
// are latched here so the frame loop can fold them into the platform event queue.
struct PointerState {
    float motion_x = 0.0f;
    float motion_y = 0.0f;
    float scroll_x = 0.0f;
    float scroll_y = 0.0f;
    float cursor_x = 0.0f;
    float cursor_y = 0.0f;
    std::uint32_t buttons = 0;
    int mice = 0;
    int keyboards = 0;
    bool captured = false;
};

void latch_mouse_motion(float dx, float dy);
void latch_mouse_scroll(float vscroll, float hscroll);
void latch_mouse_button(int mask, bool pressed);
void latch_mouse_cursor(float x, float y);
void latch_device_counts(int mice, int keyboards);
void latch_pointer_capture(bool captured);
[[nodiscard]] PointerState pointer_state() noexcept;

// Binds the engine to the running activity so the JNI upcalls have a target, and consumes the
// latched pointer state as platform events. Implemented in android_jni.cpp on Android.
void jni_attach(void* native_activity);

}  // namespace obsidian::platform::android
