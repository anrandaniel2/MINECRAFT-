// Platform layer: window, surface handle, input queue and app lifecycle.
//
// The client runs on four targets and this layer is where that difference is allowed to live:
//   * Android  - NativeActivity, ANativeWindow handed straight to the Vulkan swapchain, lifecycle
//                callbacks that destroy and recreate the swapchain instead of the process.
//   * Linux    - headless by default (CI, benchmarks, golden captures); a windowed backend is a
//                build option that talks to the compositor directly, not through SDL.
// Nothing above this layer includes an OS header.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "obsidian/base/result.hpp"

namespace obsidian::platform {

enum class PlatformKind : std::uint8_t { Headless, Android, Linux, Windows, MacOS };

enum class SurfaceKind : std::uint8_t { None, AndroidNativeWindow, Xcb, Wayland, Win32, MetalLayer };

// Pointer and key identifiers are logical, not hardware scancodes: the input mapper above this
// layer never sees an Android keycode or an evdev code.
enum class Key : std::uint16_t {
    Unknown = 0,
    W, A, S, D, E, Q, F, R, T,
    Space, Shift, Control, Escape, Enter, Tab, Backspace,
    Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
    ArrowUp, ArrowDown, ArrowLeft, ArrowRight,
    F1, F2, F3, F5, F11,
    Count
};

enum class InputEventType : std::uint8_t {
    PointerDown,
    PointerMove,
    PointerUp,
    Wheel,
    KeyDown,
    KeyUp,
    TextInput,
    Resize,
    Pause,
    Resume,
    Back,
};

struct InputEvent {
    InputEventType type = InputEventType::PointerDown;
    // Logical window coordinates in points, origin at the top-left.
    float x = 0.0f;
    float y = 0.0f;
    float delta = 0.0f;   // wheel or drag delta
    std::uint8_t pointer = 0;
    Key key = Key::Unknown;
    std::uint32_t codepoint = 0;
    bool shift = false;
    bool control = false;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
};

struct WindowDesc {
    std::string title = "Obsidian";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    // Headless windows still produce a swapchain-less surface description, which the Vulkan backend
    // turns into an offscreen render target. This is how CI captures frames.
    bool headless = true;
    bool high_dpi = true;
};

struct SurfaceTarget {
    SurfaceKind kind = SurfaceKind::None;
    void* handle = nullptr;  // ANativeWindow*, xcb_window_t, wl_surface*, HWND
};

class Window {
public:
    static base::Result<Window> create(const WindowDesc& desc);
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();

    // Drains the platform event queue; never blocks.
    void poll(std::vector<InputEvent>& events);
    // Called by the platform's lifecycle callback on Android, and by the loop on desktop.
    void request_close() noexcept { close_requested_ = true; }
    [[nodiscard]] bool close_requested() const noexcept { return close_requested_; }

    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    [[nodiscard]] float content_scale() const noexcept { return content_scale_; }
    [[nodiscard]] bool is_headless() const noexcept { return desc_.headless; }
    [[nodiscard]] PlatformKind kind() const noexcept { return kind_; }
    [[nodiscard]] SurfaceTarget surface_target() const noexcept;

    // Sleeps until the next frame deadline, or returns immediately in headless mode. Portable
    // pacing that stays out of the renderer.
    void wait_frame(double seconds) const;

private:
    Window() = default;
    WindowDesc desc_;
    PlatformKind kind_ = PlatformKind::Headless;
    SurfaceKind surface_kind_ = SurfaceKind::None;
    void* native_display_ = nullptr;
    void* native_window_ = nullptr;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    float content_scale_ = 1.0f;
    bool close_requested_ = false;
};

// ---- Event ingress --------------------------------------------------------------------------
// The platform backends (Android AInputQueue, a future X11/Wayland loop, and tests) push events
// here; Window::poll drains them. Keeping it a free queue means the input mapper can be driven
// from a test without a window at all.
void push_event(const InputEvent& event);
[[nodiscard]] std::size_t drain_events(std::vector<InputEvent>& out);
void clear_events();

// Paths used for settings, logs, cache and bundled assets. Android resolves to the app's internal
// storage; desktop resolves to XDG directories with a portable fallback next to the executable.
struct Paths {
    std::string data_dir;
    std::string config_dir;
    std::string cache_dir;
    std::string asset_dir;
    std::string log_dir;

    static Paths resolve();
};

}  // namespace obsidian::platform
