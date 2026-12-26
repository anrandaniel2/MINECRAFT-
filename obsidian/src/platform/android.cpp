#include "obsidian/platform/android.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

#include "obsidian/base/log.hpp"
#include "obsidian/platform/platform.hpp"

#if defined(__ANDROID__)
#include <android/input.h>
#include <android/keycodes.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#endif

namespace obsidian::platform::android {
namespace {

std::atomic<void*> g_window{nullptr};
std::atomic<std::uint32_t> g_width{0};
std::atomic<std::uint32_t> g_height{0};
std::atomic<bool> g_paused{true};
std::atomic<bool> g_exit{false};
std::atomic<float> g_motion_x{0.0f};
std::atomic<float> g_motion_y{0.0f};
std::atomic<float> g_scroll_x{0.0f};
std::atomic<float> g_scroll_y{0.0f};
std::atomic<float> g_cursor_x{0.0f};
std::atomic<float> g_cursor_y{0.0f};
std::atomic<std::uint32_t> g_buttons{0};
std::atomic<int> g_mice{0};
std::atomic<int> g_keyboards{0};
std::atomic<bool> g_captured{false};

// Filled by the launcher activity before the game activity starts; see set_app_dirs.
std::string g_files_dir;
std::string g_native_library_dir;

void queue_resize(std::uint32_t width, std::uint32_t height) {
    InputEvent event;
    event.type = InputEventType::Resize;
    event.width = static_cast<std::uint16_t>(width > 0xffffu ? 0xffffu : width);
    event.height = static_cast<std::uint16_t>(height > 0xffffu ? 0xffffu : height);
    push_event(event);
}

[[maybe_unused]] void queue_lifecycle(InputEventType type) {
    InputEvent event;
    event.type = type;
    push_event(event);
}

#if defined(__ANDROID__)

// The activity's input queue: ANativeActivity does not carry it, the framework reports it to
// onInputQueueCreated and the frame loop drains it.
std::atomic<AInputQueue*> g_input_queue{nullptr};

InputEventType motion_type(int32_t masked_action, bool& valid) {
    valid = true;
    switch (masked_action) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN:
            return InputEventType::PointerDown;
        case AMOTION_EVENT_ACTION_MOVE:
            return InputEventType::PointerMove;
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
        case AMOTION_EVENT_ACTION_CANCEL:
            return InputEventType::PointerUp;
        default:
            valid = false;
            return InputEventType::PointerMove;
    }
}

Key map_key(int32_t code) {
    switch (code) {
        case AKEYCODE_W: return Key::W;
        case AKEYCODE_A: return Key::A;
        case AKEYCODE_S: return Key::S;
        case AKEYCODE_D: return Key::D;
        case AKEYCODE_E: return Key::E;
        case AKEYCODE_Q: return Key::Q;
        case AKEYCODE_F: return Key::F;
        case AKEYCODE_R: return Key::R;
        case AKEYCODE_T: return Key::T;
        case AKEYCODE_SPACE: return Key::Space;
        case AKEYCODE_SHIFT_LEFT:
        case AKEYCODE_SHIFT_RIGHT: return Key::Shift;
        case AKEYCODE_CTRL_LEFT:
        case AKEYCODE_CTRL_RIGHT: return Key::Control;
        case AKEYCODE_ESCAPE:
        case AKEYCODE_BACK: return Key::Escape;
        case AKEYCODE_ENTER: return Key::Enter;
        case AKEYCODE_TAB: return Key::Tab;
        case AKEYCODE_DEL: return Key::Backspace;
        case AKEYCODE_DPAD_UP: return Key::ArrowUp;
        case AKEYCODE_DPAD_DOWN: return Key::ArrowDown;
        case AKEYCODE_DPAD_LEFT: return Key::ArrowLeft;
        case AKEYCODE_DPAD_RIGHT: return Key::ArrowRight;
        case AKEYCODE_F1: return Key::F1;
        case AKEYCODE_F2: return Key::F2;
        case AKEYCODE_F3: return Key::F3;
        case AKEYCODE_F5: return Key::F5;
        default: return Key::Unknown;
    }
}

void on_window_created(ANativeActivity* activity, ANativeWindow* window) {
    (void)activity;
    const auto width = static_cast<std::uint32_t>(ANativeWindow_getWidth(window));
    const auto height = static_cast<std::uint32_t>(ANativeWindow_getHeight(window));
    attach_window(window, width, height);
    OBS_INFO("android", "native window %ux%u", width, height);
}

void on_window_resized(ANativeActivity* activity, ANativeWindow* window) {
    (void)activity;
    const auto width = static_cast<std::uint32_t>(ANativeWindow_getWidth(window));
    const auto height = static_cast<std::uint32_t>(ANativeWindow_getHeight(window));
    attach_window(window, width, height);
}

void on_window_destroyed(ANativeActivity* activity, ANativeWindow* window) {
    (void)activity;
    (void)window;
    detach_window();
    queue_lifecycle(InputEventType::Pause);
}

void on_window_redraw(ANativeActivity* activity, ANativeWindow* window) {
    (void)activity;
    (void)window;
    queue_lifecycle(InputEventType::Resume);
}

void on_pause(ANativeActivity* activity) {
    (void)activity;
    g_paused.store(true, std::memory_order_release);
    queue_lifecycle(InputEventType::Pause);
}

void on_resume(ANativeActivity* activity) {
    (void)activity;
    g_paused.store(false, std::memory_order_release);
    queue_lifecycle(InputEventType::Resume);
}

void on_input_queue_created(ANativeActivity* activity, AInputQueue* queue) {
    (void)activity;
    g_input_queue.store(queue, std::memory_order_release);
}

void on_input_queue_destroyed(ANativeActivity* activity, AInputQueue* queue) {
    (void)activity;
    (void)queue;
    g_input_queue.store(nullptr, std::memory_order_release);
}

void on_destroy(ANativeActivity* activity) {
    (void)activity;
    g_paused.store(true, std::memory_order_release);
}

#endif  // __ANDROID__

}  // namespace

bool window_attached() noexcept { return g_window.load(std::memory_order_acquire) != nullptr; }

void* current_window() noexcept { return g_window.load(std::memory_order_acquire); }

std::uint32_t current_width() noexcept { return g_width.load(std::memory_order_acquire); }

std::uint32_t current_height() noexcept { return g_height.load(std::memory_order_acquire); }

bool wait_for_window(int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!window_attached()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool present_cpu_frame(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
#if defined(__ANDROID__)
    auto* window = static_cast<ANativeWindow*>(g_window.load(std::memory_order_acquire));
    if (window == nullptr || rgba == nullptr || width == 0u || height == 0u) {
        return false;
    }
    // One geometry change per size keeps the compositor's buffer pool stable across frames.
    static std::uint32_t geometry_width = 0;
    static std::uint32_t geometry_height = 0;
    if (geometry_width != width || geometry_height != height) {
        const int status = ANativeWindow_setBuffersGeometry(
            window, static_cast<int32_t>(width), static_cast<int32_t>(height),
            WINDOW_FORMAT_RGBA_8888);
        if (status != 0) {
            OBS_WARN("android", "window refuses %ux%u RGBA buffers (%d); presenting at surface size",
                     width, height, status);
        }
        geometry_width = width;
        geometry_height = height;
    }
    ANativeWindow_Buffer buffer{};
    if (ANativeWindow_lock(window, &buffer, nullptr) != 0) {
        OBS_WARN("android", "ANativeWindow_lock failed; dropping the frame");
        return false;
    }
    // The window may hand back more bytes per row than the frame has pixels, and its format may be
    // RGBX, so copy per row and always write an opaque alpha.
    const std::size_t rows = std::min<std::size_t>(static_cast<std::size_t>(buffer.height),
                                                   static_cast<std::size_t>(height));
    const std::size_t columns = std::min<std::size_t>(static_cast<std::size_t>(buffer.width) * 4u,
                                                      static_cast<std::size_t>(width) * 4u);
    auto* destination = static_cast<std::uint8_t*>(buffer.bits);
    const std::size_t destination_stride =
        static_cast<std::size_t>(buffer.stride > 0 ? buffer.stride : static_cast<int32_t>(width)) *
        4u;
    for (std::size_t row = 0; row < rows; ++row) {
        const std::uint8_t* source = rgba + row * static_cast<std::size_t>(width) * 4u;
        std::uint8_t* target = destination + row * destination_stride;
        std::memcpy(target, source, columns);
        for (std::size_t column = 3; column < columns; column += 4u) {
            target[column] = 0xffu;
        }
    }
    const int posted = ANativeWindow_unlockAndPost(window);
    if (posted != 0) {
        OBS_WARN("android", "ANativeWindow_unlockAndPost failed (%d)", posted);
        return false;
    }
    return true;
#else
    (void)rgba;
    (void)width;
    (void)height;
    return false;
#endif
}

void request_exit() { g_exit.store(true, std::memory_order_release); }

bool exit_requested() noexcept { return g_exit.load(std::memory_order_acquire); }

void attach_window(void* native_window, std::uint32_t width, std::uint32_t height) {
    g_window.store(native_window, std::memory_order_release);
    g_width.store(width, std::memory_order_release);
    g_height.store(height, std::memory_order_release);
    queue_resize(width, height);
}

void detach_window() {
    g_window.store(nullptr, std::memory_order_release);
    queue_resize(0, 0);
}

bool paused() noexcept { return g_paused.load(std::memory_order_acquire); }

void set_app_dirs(std::string files, std::string native_libraries) {
    g_files_dir = std::move(files);
    g_native_library_dir = std::move(native_libraries);
}

const std::string& files_dir() { return g_files_dir; }

const std::string& native_library_dir() { return g_native_library_dir; }

void latch_mouse_motion(float dx, float dy) {
    g_motion_x.store(dx, std::memory_order_relaxed);
    g_motion_y.store(dy, std::memory_order_relaxed);
}

void latch_mouse_scroll(float vscroll, float hscroll) {
    g_scroll_y.store(vscroll, std::memory_order_relaxed);
    g_scroll_x.store(hscroll, std::memory_order_relaxed);
}

void latch_mouse_button(int mask, bool pressed) {
    const auto bit = static_cast<std::uint32_t>(mask);
    if (pressed) {
        g_buttons.fetch_or(bit, std::memory_order_relaxed);
    } else {
        g_buttons.fetch_and(~bit, std::memory_order_relaxed);
    }
}

void latch_mouse_cursor(float x, float y) {
    g_cursor_x.store(x, std::memory_order_relaxed);
    g_cursor_y.store(y, std::memory_order_relaxed);
}

void latch_device_counts(int mice, int keyboards) {
    g_mice.store(mice, std::memory_order_relaxed);
    g_keyboards.store(keyboards, std::memory_order_relaxed);
}

void latch_pointer_capture(bool captured) {
    g_captured.store(captured, std::memory_order_relaxed);
}

PointerState pointer_state() noexcept {
    PointerState state;
    state.motion_x = g_motion_x.load(std::memory_order_relaxed);
    state.motion_y = g_motion_y.load(std::memory_order_relaxed);
    state.scroll_x = g_scroll_x.load(std::memory_order_relaxed);
    state.scroll_y = g_scroll_y.load(std::memory_order_relaxed);
    state.cursor_x = g_cursor_x.load(std::memory_order_relaxed);
    state.cursor_y = g_cursor_y.load(std::memory_order_relaxed);
    state.buttons = g_buttons.load(std::memory_order_relaxed);
    state.mice = g_mice.load(std::memory_order_relaxed);
    state.keyboards = g_keyboards.load(std::memory_order_relaxed);
    state.captured = g_captured.load(std::memory_order_relaxed);
    return state;
}

#if defined(__ANDROID__)

bool install_lifecycle() { return true; }

void pump_input() {
    AInputQueue* queue = g_input_queue.load(std::memory_order_acquire);
    if (queue == nullptr) {
        return;
    }
    // A native activity receives nothing unless it drains the queue itself: get, dispatch, finish.
    AInputEvent* event = nullptr;
    while (AInputQueue_getEvent(queue, &event) >= 0) {
        if (event == nullptr) {
            break;
        }
        // A pre-dispatch that claims the event means the system handled it (for example the back
        // key), so the engine must not consume it a second time.
        if (AInputQueue_preDispatchEvent(queue, event) != 0) {
            continue;
        }
        (void)translate_android_input(event);
        AInputQueue_finishEvent(queue, event, 1);
    }
}

bool translate_android_input(void* input_event) {
    auto* event = static_cast<AInputEvent*>(input_event);
    const int32_t type = AInputEvent_getType(event);
    if (type == AINPUT_EVENT_TYPE_KEY) {
        InputEvent mapped;
        const int32_t action = AKeyEvent_getAction(event);
        if (action != AKEY_EVENT_ACTION_DOWN && action != AKEY_EVENT_ACTION_UP) {
            return false;
        }
        mapped.type = action == AKEY_EVENT_ACTION_DOWN ? InputEventType::KeyDown
                                                       : InputEventType::KeyUp;
        mapped.key = map_key(AKeyEvent_getKeyCode(event));
        if (mapped.key == Key::Unknown) {
            return false;
        }
        push_event(mapped);
        return true;
    }
    if (type != AINPUT_EVENT_TYPE_MOTION) {
        return false;
    }
    const int32_t action = AMotionEvent_getAction(event);
    bool valid = true;
    const InputEventType mapped_type =
        motion_type(action & AMOTION_EVENT_ACTION_MASK, valid);
    if (!valid) {
        return false;
    }
    const std::size_t pointer_index =
        static_cast<std::size_t>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                                 AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    InputEvent mapped;
    mapped.type = mapped_type;
    mapped.x = AMotionEvent_getX(event, pointer_index);
    mapped.y = AMotionEvent_getY(event, pointer_index);
    mapped.pointer =
        static_cast<std::uint8_t>(AMotionEvent_getPointerId(event, pointer_index) & 0xff);
    push_event(mapped);
    return true;
}

#else

bool install_lifecycle() {
    OBS_DEBUG("android", "not an Android build; lifecycle glue disabled");
    return false;
}

bool translate_android_input(void*) { return false; }

void pump_input() {}
void jni_attach(void*) {}
void report_ready() {}
void report_failure(const std::string&) {}

#endif

}  // namespace obsidian::platform::android

#if defined(__ANDROID__)
// Engine entry point, defined in src/main.cpp.
int obsidian_android_main(int argc, char** argv);

extern "C" void ANativeActivity_onCreate(ANativeActivity* activity, void* saved_state,
                                        size_t saved_size) {
    (void)saved_state;
    (void)saved_size;
    activity->callbacks->onNativeWindowCreated = obsidian::platform::android::on_window_created;
    activity->callbacks->onNativeWindowResized = obsidian::platform::android::on_window_resized;
    activity->callbacks->onNativeWindowRedrawNeeded = obsidian::platform::android::on_window_redraw;
    activity->callbacks->onNativeWindowDestroyed = obsidian::platform::android::on_window_destroyed;
    activity->callbacks->onPause = obsidian::platform::android::on_pause;
    activity->callbacks->onResume = obsidian::platform::android::on_resume;
    activity->callbacks->onDestroy = obsidian::platform::android::on_destroy;
    activity->callbacks->onInputQueueCreated = obsidian::platform::android::on_input_queue_created;
    activity->callbacks->onInputQueueDestroyed =
        obsidian::platform::android::on_input_queue_destroyed;

    // The Java shell calls into this library (setup, mouse ingress) and the engine calls back into
    // the activity (startup readiness), so the activity has to be known before either happens.
    obsidian::platform::android::jni_attach(activity);

    // The engine runs on its own thread: onCreate must return so the system can deliver the
    // window, input queue and lifecycle callbacks the engine is waiting for.
    std::thread engine([] {
        char name[] = "obsidian";
        char* argv[] = {name, nullptr};
        obsidian_android_main(1, argv);
    });
    engine.detach();
}
#endif
