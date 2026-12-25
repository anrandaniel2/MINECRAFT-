#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace obsidian::ui {

struct Color {
    float r{}, g{}, b{}, a{1};
    [[nodiscard]] std::array<float, 4> rgba() const {
        return {r, g, b, a};
    }
};
inline constexpr Color from_rgba(std::uint32_t rgba) {
    return {float((rgba >> 24) & 255) / 255.f, float((rgba >> 16) & 255) / 255.f,
            float((rgba >> 8) & 255) / 255.f, float(rgba & 255) / 255.f};
}
inline constexpr Color kPaper = from_rgba(0xffffffff), kInk = from_rgba(0x000000ff),
                       kBackground = from_rgba(0x181818ff);
inline constexpr Color kPanel = from_rgba(0x242424ff), kPanelBorder = from_rgba(0x3b3b3bff),
                       kMuted = from_rgba(0xaaaaaaff);
inline constexpr Color kGreen = from_rgba(0x3c8527ff), kGreenTop = from_rgba(0x69a844ff),
                       kGreenBottom = from_rgba(0x2c651cff);
inline constexpr float kRem = 5.f, kButtonHeight = 4.f, kButtonDepth = .4f;
inline constexpr float kSpace[] = {0.f, .2f, .4f, 1.f, 2.f, 3.f, 4.f};

struct Rect {
    float x{}, y{}, w{}, h{};
    [[nodiscard]] bool contains(float px, float py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }
};
struct DrawRect {
    Rect rect;
    Color color;
    int texture{-1};
    std::array<float, 4> uv{0, 0, 1, 1};
};
struct DrawText {
    std::string text;
    float x{}, y{}, size{};
    Color color;
    int align{}, font{};
    bool shadow{};
};
struct Hit {
    Rect rect;
    std::string action;
};
struct Scene {
    std::vector<DrawRect> rects;
    std::vector<DrawText> texts;
    std::vector<Hit> hits;
};

void rect(Scene& scene, Rect bounds, Color color, int texture = -1,
          std::array<float, 4> uv = {0, 0, 1, 1});
void text(Scene& scene, std::string_view text, float x, float y, float size, Color color = kPaper,
          int align = 0, int font = 0, bool shadow = false);
void button(Scene& scene, Rect bounds, std::string_view title, std::string_view action,
            bool primary = false, bool hover = false);
[[nodiscard]] float gui_rem(float width, float height);
[[nodiscard]] Scene home(float width, float height, std::string_view gamertag = "",
                         bool offline = true, float rem = 0.f, bool replays = false,
                         bool event = false, bool update = false);
[[nodiscard]] Scene loading(float width, float height, float progress, std::string_view message);
[[nodiscard]] std::string hit(const Scene& scene, float x, float y);

} // namespace obsidian::ui
