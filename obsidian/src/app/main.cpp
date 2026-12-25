#include <obsidian/bridge/client.hpp>
#include <obsidian/bridge/contract.hpp>
#include <obsidian/assets/assets.hpp>
#include <obsidian/ui/theme.hpp>
#include <obsidian/version.hpp>
#ifdef OBSIDIAN_VULKAN
#include <obsidian/render/vulkan.hpp>
#endif
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {
void help() {
    std::cout << "OBSIDIAN — experimental native C++20 client\n\nUsage: obsidian [--help] "
                 "[--version] [--screenshot PATH] [--width N] [--height N] [--benchmark FRAMES] "
                 "[--status SOCKET_DIR]\n\nThe Rust client remains the default; native gameplay "
                 "and parity are not implemented or verified.\n";
}
int number(const std::string& s) {
    return std::stoi(s);
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::vector<std::string> a(argv + 1, argv + argc);
        std::string screenshot, status;
        int width = 1280, height = 720, frames = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i] == "--help") {
                help();
                return 0;
            }
            if (a[i] == "--version") {
                std::cout << "OBSIDIAN " << obsidian::kVersion << " / " << obsidian::kProductName
                          << ' ' << obsidian::kCinnabarVersion << " / Minecraft "
                          << obsidian::bridge::contract::GAME_VERSION << '\n';
                return 0;
            }
            if (a[i] == "--screenshot" && i + 1 < a.size())
                screenshot = a[++i];
            else if (a[i] == "--width" && i + 1 < a.size())
                width = number(a[++i]);
            else if (a[i] == "--height" && i + 1 < a.size())
                height = number(a[++i]);
            else if (a[i] == "--benchmark" && i + 1 < a.size())
                frames = number(a[++i]);
            else if (a[i] == "--status" && i + 1 < a.size())
                status = a[++i];
            else if (a[i] == "--headless") {
            } else {
                std::cerr << "unknown or incomplete option: " << a[i] << '\n';
                return 2;
            }
        }
        if (width < 1 || height < 1 || frames < 0) {
            std::cerr << "invalid dimensions or frame count\n";
            return 2;
        }
        if (!status.empty()) {
            auto j = obsidian::bridge::Control(status).status();
            std::cout << j.dump() << '\n';
            return 0;
        }
#ifdef OBSIDIAN_VULKAN
        if (!screenshot.empty() || frames) {
            obsidian::render::Renderer renderer(
                {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});
            auto scene = obsidian::ui::home(float(width), float(height));
            auto image = renderer.render(scene);
            if (!screenshot.empty())
                obsidian::assets::write_png(screenshot, image);
            if (frames) {
                std::vector<double> times;
                times.reserve(frames);
                for (int i = 0; i < frames; ++i) {
                    auto begin = std::chrono::steady_clock::now();
                    (void)renderer.render(scene);
                    auto end = std::chrono::steady_clock::now();
                    times.push_back(std::chrono::duration<double, std::milli>(end - begin).count());
                }
                std::sort(times.begin(), times.end());
                const auto p = [&](double f) {
                    return times[std::min(times.size() - 1,
                                          static_cast<std::size_t>(f * (times.size() - 1)))];
                };
                auto stats = renderer.statistics();
                auto report = obsidian::core::Json::object();
                report.set("device", obsidian::core::Json(stats.device));
                report.set("driver", obsidian::core::Json(stats.driver));
                report.set("frames", obsidian::core::Json(frames));
                report.set("width", obsidian::core::Json(width));
                report.set("height", obsidian::core::Json(height));
                report.set("p50_ms", obsidian::core::Json(p(.5)));
                report.set("p95_ms", obsidian::core::Json(p(.95)));
                report.set("p99_ms", obsidian::core::Json(p(.99)));
                std::cout << report.dump() << '\n';
            } else {
                auto stats = renderer.statistics();
                std::cout << "rendered " << width << 'x' << height << " on " << stats.device << " ("
                          << stats.frame_ms << " ms)\n";
            }
            return 0;
        }
#else
        if (!screenshot.empty() || frames) {
            std::cerr << "Vulkan renderer disabled at build time\n";
            return 2;
        }
#endif
        help();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "OBSIDIAN: " << e.what() << '\n';
        return 1;
    }
}
