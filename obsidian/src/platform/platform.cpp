#include "obsidian/platform/platform.hpp"

#include <chrono>
#include <thread>

#include "obsidian/base/log.hpp"
#include "obsidian/platform/android.hpp"

namespace obsidian::platform {
namespace {

#if defined(__ANDROID__)
constexpr PlatformKind kHostKind = PlatformKind::Android;
#elif defined(_WIN32)
constexpr PlatformKind kHostKind = PlatformKind::Windows;
#elif defined(__APPLE__)
constexpr PlatformKind kHostKind = PlatformKind::MacOS;
#else
constexpr PlatformKind kHostKind = PlatformKind::Linux;
#endif

}  // namespace

base::Result<Window> Window::create(const WindowDesc& desc) {
    Window window;
    window.desc_ = desc;
    window.kind_ = desc.headless ? PlatformKind::Headless : kHostKind;
    window.width_ = desc.width;
    window.height_ = desc.height;
    window.content_scale_ = 1.0f;

    if (desc.headless) {
        window.surface_kind_ = SurfaceKind::None;
        OBS_INFO("platform", "headless window %ux%u", desc.width, desc.height);
        return base::Result<Window>{std::move(window)};
    }

#if defined(__ANDROID__)
    // The NativeActivity publishes its ANativeWindow from a lifecycle callback that runs after the
    // engine thread starts, so wait for it rather than assuming it is already there.
    if (!android::wait_for_window(5000)) {
        OBS_WARN("platform", "no native window after 5s; running headless until one arrives");
        window.kind_ = PlatformKind::Headless;
        window.surface_kind_ = SurfaceKind::None;
        return base::Result<Window>{std::move(window)};
    }
    window.native_window_ = android::current_window();
    window.width_ = android::current_width();
    window.height_ = android::current_height();
    window.surface_kind_ = SurfaceKind::AndroidNativeWindow;
    return base::Result<Window>{std::move(window)};
#else
    // Desktop windowing is build-gated: a phone build carries no compositor code, and a CI build
    // carries no window at all. The headless path above is the supported default.
    OBS_WARN("platform", "no windowing backend compiled in; falling back to headless");
    window.kind_ = PlatformKind::Headless;
    window.surface_kind_ = SurfaceKind::None;
    return base::Result<Window>{std::move(window)};
#endif
}

Window::Window(Window&& other) noexcept
    : desc_(std::move(other.desc_)),
      kind_(other.kind_),
      surface_kind_(other.surface_kind_),
      native_display_(other.native_display_),
      native_window_(other.native_window_),
      width_(other.width_),
      height_(other.height_),
      content_scale_(other.content_scale_),
      close_requested_(other.close_requested_) {
    other.native_display_ = nullptr;
    other.native_window_ = nullptr;
    other.close_requested_ = true;
}

Window& Window::operator=(Window&& other) noexcept {
    if (this != &other) {
        desc_ = std::move(other.desc_);
        kind_ = other.kind_;
        surface_kind_ = other.surface_kind_;
        native_display_ = other.native_display_;
        native_window_ = other.native_window_;
        width_ = other.width_;
        height_ = other.height_;
        content_scale_ = other.content_scale_;
        close_requested_ = other.close_requested_;
        other.native_display_ = nullptr;
        other.native_window_ = nullptr;
        other.close_requested_ = true;
    }
    return *this;
}

Window::~Window() = default;

void Window::poll(std::vector<InputEvent>& events) {
#if defined(__ANDROID__)
    // Android delivers input through a queue the activity has to drain, and the platform layer
    // folds pointer ingress from the Java listeners into the same queue.
    android::pump_input();
#endif
    // Backends push into the shared queue; see input.cpp. Resize events also update this window so
    // the swapchain follows the surface without a second source of truth.
    const std::size_t drained = drain_events(events);
    if (drained == 0) {
        return;
    }
    for (const InputEvent& event : events) {
        if (event.type == InputEventType::Resize && event.width > 0 && event.height > 0) {
            width_ = event.width;
            height_ = event.height;
        }
    }
}

SurfaceTarget Window::surface_target() const noexcept { return SurfaceTarget{surface_kind_, native_window_}; }

void Window::wait_frame(double seconds) const {
    if (seconds <= 0.0) {
        return;
    }
    const auto target = std::chrono::duration<double>(seconds);
    std::this_thread::sleep_for(target);
}

}  // namespace obsidian::platform
