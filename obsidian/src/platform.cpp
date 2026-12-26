// Desktop window via runtime-resolved libX11 (no build-time headers), plus
// headless/Android state. The Xlib ABI used here is the small stable subset
// needed to create a Vulkan Xlib surface and receive input events; function
// pointers are resolved from libX11.so.6 at runtime so the client builds
// and runs on minimal systems.
#include "obsidian/platform.hpp"

#include <dlfcn.h>

#include <array>
#include <cstring>

namespace obsidian::platform {
namespace {

#if defined(__linux__) && !defined(__ANDROID__)
struct X11Api {
    void* handle = nullptr;
    void* (*openDisplay)(const char*) = nullptr;
    int (*closeDisplay)(void*) = nullptr;
    void* (*createSimpleWindow)(void*, void*, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long) = nullptr;
    int (*selectInput)(void*, unsigned long long, long) = nullptr;
    int (*mapWindow)(void*, unsigned long) = nullptr;
    int (*flush)(void*) = nullptr;
    int (*nextEvent)(void*, void*) = nullptr;
    int (*pending)(void*) = nullptr;
    void* (*defaultRootWindow)(void*) = nullptr;
    unsigned long (*blackPixel)(void*, int) = nullptr;
    unsigned long (*whitePixel)(void*, int) = nullptr;
    int (*getErrorHandlerDummy)() = nullptr;
};

// XEvent is 192 bytes on LP64; allocate generously and read fields at the
// documented offsets for the event types we handle.
struct XEventBuffer {
    alignas(8) std::array<uint8_t, 192> bytes{};
    [[nodiscard]] int type() const { return *reinterpret_cast<const int*>(bytes.data()); }
    template <typename T>
    [[nodiscard]] T at(size_t offset) const { return *reinterpret_cast<const T*>(bytes.data() + offset); }
};

// Offsets within XKeyEvent/XButtonEvent/XMotionEvent/XConfigureEvent on LP64:
//   type(0) serial(8) send_event(16) display(24)
//   window(32)
//   root(40) subwindow(48) time(56) x(64) y(68) x_root(72) y_root(76) state(80)
//   keycode(88) same_screen(92) ...
// Creates the generic event types.
constexpr int kKeyPress = 2, kKeyRelease = 3, kButtonPress = 4, kButtonRelease = 5;
constexpr int kMotionNotify = 6, kExpose = 12, kConfigureNotify = 22, kDestroyNotify = 17;
constexpr int kFocusIn = 9, kFocusOut = 10, kMapNotify = 19, kVisibilityNotify = 15;

X11Api& x11Api() {
    static X11Api api;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        const char* names[] = {"libX11.so.6", "libX11.so", nullptr};
        for (const char** n = names; *n != nullptr && api.handle == nullptr; ++n)
            api.handle = ::dlopen(*n, RTLD_NOW | RTLD_GLOBAL);
        if (api.handle != nullptr) {
            auto sym = [&](const char* name) { return ::dlsym(api.handle, name); };
            api.openDisplay = reinterpret_cast<decltype(api.openDisplay)>(sym("XOpenDisplay"));
            api.closeDisplay = reinterpret_cast<decltype(api.closeDisplay)>(sym("XCloseDisplay"));
            api.createSimpleWindow = reinterpret_cast<decltype(api.createSimpleWindow)>(sym("XCreateSimpleWindow"));
            api.selectInput = reinterpret_cast<decltype(api.selectInput)>(sym("XSelectInput"));
            api.mapWindow = reinterpret_cast<decltype(api.mapWindow)>(sym("XMapWindow"));
            api.flush = reinterpret_cast<decltype(api.flush)>(sym("XFlush"));
            api.nextEvent = reinterpret_cast<decltype(api.nextEvent)>(sym("XNextEvent"));
            api.pending = reinterpret_cast<decltype(api.pending)>(sym("XPending"));
            api.defaultRootWindow = reinterpret_cast<decltype(api.defaultRootWindow)>(sym("XDefaultRootWindow"));
            api.blackPixel = reinterpret_cast<decltype(api.blackPixel)>(sym("XBlackPixel"));
            api.whitePixel = reinterpret_cast<decltype(api.whitePixel)>(sym("XWhitePixel"));
        }
    }
    return api;
}

class X11Window final : public Window {
public:
    X11Window(void* display, void* window, int width, int height) {
        display_ = display;
        window_ = window;
        surface_.windowHandle = window;
        surface_.displayHandle = display;
        surface_.isAndroidWindow = false;
        surface_.width = width;
        surface_.height = height;
    }
    ~X11Window() override {
        auto& api = x11Api();
        if (api.handle != nullptr && api.closeDisplay != nullptr && display_ != nullptr)
            api.closeDisplay(display_);
    }
    bool pollEvent(Event& out) override {
        auto& api = x11Api();
        if (api.pending == nullptr || api.pending(display_) == 0) return false;
        XEventBuffer event{};
        api.nextEvent(display_, &event);
        int type = event.type();
        out = Event{};
        switch (type) {
            case kKeyPress:
            case kKeyRelease:
                out.type = type == kKeyPress ? EventType::KeyDown : EventType::KeyUp;
                out.keyCode = event.at<int>(88);
                out.pressed = type == kKeyPress;
                out.x = float(event.at<int>(64));
                out.y = float(event.at<int>(68));
                return true;
            case kButtonPress:
            case kButtonRelease:
                out.type = EventType::MouseButton;
                out.button = event.at<unsigned int>(88);
                out.pressed = type == kButtonPress;
                out.x = float(event.at<int>(64));
                out.y = float(event.at<int>(68));
                if (out.button == 4 || out.button == 5) {
                    out.type = EventType::MouseScroll;
                    out.dy = out.button == 4 ? 1.0F : -1.0F;
                }
                return true;
            case kMotionNotify:
                out.type = EventType::MouseMove;
                out.x = float(event.at<int>(64));
                out.y = float(event.at<int>(68));
                return true;
            case kConfigureNotify:
                surface_.width = event.at<int>(88);
                surface_.height = event.at<int>(92);
                out.type = EventType::Resize;
                out.width = surface_.width;
                out.height = surface_.height;
                return true;
            case kDestroyNotify:
                out.type = EventType::Close;
                closed_ = true;
                return true;
            case kFocusIn:
                out.type = EventType::FocusGained;
                return true;
            case kFocusOut:
                out.type = EventType::FocusLost;
                return true;
            default:
                return false;
        }
    }

private:
    void* display_ = nullptr;
    void* window_ = nullptr;
};
#endif

class HeadlessWindow final : public Window {
public:
    HeadlessWindow(int width, int height) {
        surface_.width = width;
        surface_.height = height;
    }
    bool pollEvent(Event&) override { return false; }
};

} // namespace

std::unique_ptr<Window> createDesktopWindow(int width, int height, const char* title, std::string& error) {
#if defined(__linux__) && !defined(__ANDROID__)
    (void)title;
    auto& api = x11Api();
    if (api.handle == nullptr || api.openDisplay == nullptr) {
        error = "libX11.so.6 is not available on this system";
        return nullptr;
    }
    void* display = api.openDisplay(nullptr);
    if (display == nullptr) {
        error = "cannot open X11 display (is DISPLAY set?)";
        return nullptr;
    }
    void* root = api.defaultRootWindow(display);
    unsigned long black = api.blackPixel(display, 0);
    void* window = api.createSimpleWindow(display, root, 0, 0, unsigned(width), unsigned(height),
                                          0, black, black);
    // KeyPress/Release, ButtonPress/Release, PointerMotion, Exposure,
    // StructureNotify, FocusChange.
    constexpr long kMask = (1L << 0) | (1L << 1) | (1L << 2) | (1L << 3) | (1L << 6) |
                           (1L << 15) | (1L << 17) | (1L << 21);
    api.selectInput(display, reinterpret_cast<unsigned long>(window), kMask);
    api.mapWindow(display, reinterpret_cast<unsigned long>(window));
    api.flush(display);
    return std::make_unique<X11Window>(display, window, width, height);
#else
    (void)width; (void)height; (void)title;
    error = "desktop X11 windows are only implemented for Linux in this build";
    return nullptr;
#endif
}

std::unique_ptr<Window> createHeadlessWindow(int width, int height) {
    return std::make_unique<HeadlessWindow>(width, height);
}

AndroidState& androidState() {
    static AndroidState state;
    return state;
}

} // namespace obsidian::platform
