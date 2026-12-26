// Platform window/input abstraction.
//
// Desktop: a minimal X11 window created through runtime-resolved libX11
// (no build-time X11 headers required) feeding Vulkan's Xlib surface.
// Android: ANativeWindow supplied by the Java host activity; touch/key
// events arrive through JNI callbacks into the same event queue.
#pragma once

#include "obsidian/core.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <queue>
#include <string>
#include <vector>

namespace obsidian::platform {

enum class EventType : uint8_t {
    None, Close, Resize, KeyDown, KeyUp, MouseMove, MouseButton, MouseScroll,
    TouchBegin, TouchMove, TouchEnd, FocusGained, FocusLost, GamepadAxis, GamepadButton,
};

struct Event {
    EventType type = EventType::None;
    int width = 0, height = 0;      // Resize
    int keyCode = 0;                // KeyDown/KeyUp (platform keycode)
    int button = 0;                 // MouseButton / GamepadButton
    bool pressed = false;
    float x = 0.0F, y = 0.0F;       // pointer position (logical pixels)
    float dx = 0.0F, dy = 0.0F;     // relative motion / scroll delta
    float axisValue = 0.0F;         // GamepadAxis
    uint32_t touchId = 0;
    uint32_t modifiers = 0;
};

struct SurfaceInfo {
    void* windowHandle = nullptr;  // X11 Window (uintptr) or ANativeWindow*
    void* displayHandle = nullptr; // X11 Display* (desktop only)
    bool isAndroidWindow = false;
    int width = 0, height = 0;
};

class Window {
public:
    virtual ~Window() = default;
    virtual bool pollEvent(Event& out) = 0;
    void pushEvent(Event event) { queue_.push(event); }
    [[nodiscard]] const SurfaceInfo& surfaceInfo() const { return surface_; }
    [[nodiscard]] int width() const { return surface_.width; }
    [[nodiscard]] int height() const { return surface_.height; }
    [[nodiscard]] bool shouldClose() const { return closed_; }
    void requestClose() { closed_ = true; }
    // Drains the internal queue first, then platform events.
    bool nextEvent(Event& out) {
        if (!queue_.empty()) { out = queue_.front(); queue_.pop(); return true; }
        return pollEvent(out);
    }

protected:
    SurfaceInfo surface_{};
    bool closed_ = false;

private:
    std::queue<Event> queue_;
};

// Creates the desktop X11 window. Returns nullptr (with `error` set) when
// no display is available; callers fall back to offscreen rendering.
[[nodiscard]] std::unique_ptr<Window> createDesktopWindow(int width, int height, const char* title, std::string& error);
// Null window for headless runs and tests.
[[nodiscard]] std::unique_ptr<Window> createHeadlessWindow(int width, int height);

// Android entry state shared with the JNI glue (apps/android_entry.cpp).
struct AndroidState {
    void* nativeWindow = nullptr; // ANativeWindow*
    int width = 0, height = 0;
    bool hasWindow = false;
    bool running = false;
    std::queue<Event> events;
};
[[nodiscard]] AndroidState& androidState();

} // namespace obsidian::platform
