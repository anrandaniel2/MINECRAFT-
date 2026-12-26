// Obsidian client entry point.
//
// One binary for desktop, CI and Android: the platform layer decides whether a window exists, and
// the app decides whether a Vulkan driver is usable. Exit codes are meaningful for CI:
//   0 success, 1 initialisation failure, 2 usage error, 3 frame failure.
#include <cstdio>
#include <cstring>
#include <string>

#include "obsidian/core/app.hpp"

#if defined(__ANDROID__)
#include "obsidian/platform/android.hpp"
#endif

namespace {

int run_client(int argc, char** argv) {
    obsidian::core::App app;
    const std::string usage = app.parse_arguments(argc, argv);
    if (!usage.empty()) {
        std::fputs(usage.c_str(), stderr);
        return 0;
    }
    if (auto status = app.initialize(); !status.ok()) {
        const std::string message{status.error().message()};
        std::fprintf(stderr, "obsidian: init failed: %s\n", message.c_str());
#if defined(__ANDROID__)
        // Nothing else would replace the startup overlay: the player would watch it forever.
        obsidian::platform::android::report_failure("Cannot start: " + message);
#endif
        return 1;
    }
    auto status = app.run();
    if (!status.ok()) {
        const std::string message{status.error().message()};
        std::fprintf(stderr, "obsidian: run failed: %s\n", message.c_str());
#if defined(__ANDROID__)
        obsidian::platform::android::report_failure("Render loop stopped: " + message);
#endif
        return 3;
    }
    std::printf("%s\n", app.benchmark_report().c_str());
    app.shutdown();
    return 0;
}

}  // namespace

#if defined(__ANDROID__)
// NativeActivity hands control here; see platform/android.cpp.
int obsidian_android_main(int argc, char** argv) { return run_client(argc, argv); }
#else
int main(int argc, char** argv) { return run_client(argc, argv); }
#endif
