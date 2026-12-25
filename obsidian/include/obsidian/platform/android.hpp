// Android lifecycle glue.
//
// Obsidian uses NativeActivity, not a Java activity wrapper: the surface arrives as an
// ANativeWindow and goes straight to the Vulkan swapchain. The lifecycle callbacks exist so the
// engine can release the swapchain on background and rebuild it on foreground, which is what
// Android requires and what the reference client also does.
#pragma once

#include <cstdint>

namespace obsidian::platform::android {

// True on a device where a NativeActivity window is currently attached.
[[nodiscard]] bool window_attached() noexcept;

// Hands the current ANativeWindow to the platform layer. Called from the lifecycle callbacks.
void attach_window(void* native_window, std::uint32_t width, std::uint32_t height);
void detach_window();

// Installs the NativeActivity callbacks. Builds that are not Android return false so the caller
// can fall back to the headless loop.
[[nodiscard]] bool install_lifecycle();

// True when the OS asked the activity to pause; the main loop should stop submitting frames.
[[nodiscard]] bool paused() noexcept;

// Translates one AInputEvent into the platform event queue. Returns true when the event was
// consumed by the UI or the game; Android's default handling then skips it.
bool translate_android_input(void* input_event);

}  // namespace obsidian::platform::android
