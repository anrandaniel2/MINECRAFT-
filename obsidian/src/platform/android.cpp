#include "obsidian/platform/android.hpp"

#include <atomic>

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

int32_t on_input_event(AInputEvent* event);

struct EngineState {
    ANativeActivity* activity = nullptr;
};

EngineState g_engine;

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
    activity->inputQueue = queue;
}

void on_input_queue_destroyed(ANativeActivity* activity, AInputQueue* queue) {
    (void)queue;
    activity->inputQueue = nullptr;
}

void on_destroy(ANativeActivity* activity) {
    (void)activity;
    g_paused.store(true, std::memory_order_release);
}

#endif  // __ANDROID__

}  // namespace

bool window_attached() noexcept { return g_window.load(std::memory_order_acquire) != nullptr; }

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

#if defined(__ANDROID__)

bool install_lifecycle() { return true; }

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

    char name[] = "obsidian";
    char* argv[] = {name, nullptr};
    obsidian_android_main(1, argv);
}
#endif
