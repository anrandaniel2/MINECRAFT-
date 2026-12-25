// 2D draw list shared by the UI layer and the UI renderer.
//
// The UI builds a flat, ordered command list each frame; the renderer turns it into one vertex
// buffer and one draw per pipeline+texture batch. Keeping the list backend-neutral is what lets the
// reference rasteriser produce pixel-identical UI screenshots for the regression tests.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "obsidian/gpu/types.hpp"

namespace obsidian::render {

struct Color {
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;

    [[nodiscard]] static constexpr Color rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                              std::uint8_t a = 255) noexcept {
        return Color{r, g, b, a};
    }
    [[nodiscard]] static constexpr Color from_hex(std::uint32_t r6g6b6, std::uint8_t alpha = 255)
        noexcept {
        return Color{static_cast<std::uint8_t>((r6g6b6 >> 16u) & 0xffu),
                     static_cast<std::uint8_t>((r6g6b6 >> 8u) & 0xffu),
                     static_cast<std::uint8_t>(r6g6b6 & 0xffu), alpha};
    }
    [[nodiscard]] constexpr Color with_alpha(std::uint8_t value) const noexcept {
        return Color{r, g, b, value};
    }
    [[nodiscard]] constexpr Color scale(float factor) const noexcept {
        auto channel = [factor](std::uint8_t value) {
            const float scaled = static_cast<float>(value) * factor;
            return static_cast<std::uint8_t>(scaled < 0.0f ? 0.0f : (scaled > 255.0f ? 255.0f
                                                                                    : scaled));
        };
        return Color{channel(r), channel(g), channel(b), a};
    }
};

struct Rect2 {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    [[nodiscard]] float right() const noexcept { return x + width; }
    [[nodiscard]] float bottom() const noexcept { return y + height; }
    [[nodiscard]] bool contains(float px, float py) const noexcept {
        return px >= x && px < right() && py >= y && py < bottom();
    }
    [[nodiscard]] Rect2 inset(float amount) const noexcept {
        return Rect2{x + amount, y + amount, width - 2.0f * amount, height - 2.0f * amount};
    }
    [[nodiscard]] Rect2 inset(float left, float top, float right_amount,
                              float bottom_amount) const noexcept {
        return Rect2{x + left, y + top, width - left - right_amount, height - top - bottom_amount};
    }
};

// A region of the UI sprite atlas, in texel coordinates.
struct SpriteRect {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
};

enum class DrawKind : std::uint8_t { Solid, Sprite, Text };

struct DrawCommand {
    DrawKind kind = DrawKind::Solid;
    Rect2 rect;
    Color color;
    SpriteRect sprite;
    // Sprite atlas page (0 = UI sprite atlas, 1 = font atlas).
    std::uint8_t page = 0;
    std::string text;
    float text_scale = 2.0f;
    bool shadow = true;
};

struct DrawList {
    std::vector<DrawCommand> commands;
    // Screen size the list was laid out for; the renderer uses it to scale to the real surface.
    float reference_width = 1280.0f;
    float reference_height = 720.0f;
    float scale = 1.0f;
    Rect2 scissor;  // empty = no scissor

    void clear() {
        commands.clear();
        scissor = Rect2{};
    }
    void rect(const Rect2& rect, Color color) {
        DrawCommand command;
        command.kind = DrawKind::Solid;
        command.rect = rect;
        command.color = color;
        commands.push_back(std::move(command));
    }
    void outline(const Rect2& rect, Color color, float thickness) {
        this->rect(Rect2{rect.x, rect.y, rect.width, thickness}, color);
        this->rect(Rect2{rect.x, rect.bottom() - thickness, rect.width, thickness}, color);
        this->rect(Rect2{rect.x, rect.y, thickness, rect.height}, color);
        this->rect(Rect2{rect.right() - thickness, rect.y, thickness, rect.height}, color);
    }
    void sprite(const Rect2& rect, SpriteRect sprite, Color tint = Color{}, std::uint8_t page = 0) {
        DrawCommand command;
        command.kind = DrawKind::Sprite;
        command.rect = rect;
        command.sprite = sprite;
        command.color = tint;
        command.page = page;
        commands.push_back(std::move(command));
    }
    void text(float x, float y, std::string value, Color color, float text_scale = 2.0f,
              bool shadow = true) {
        DrawCommand command;
        command.kind = DrawKind::Text;
        command.rect = Rect2{x, y, 0.0f, 0.0f};
        command.color = color;
        command.text = std::move(value);
        command.text_scale = text_scale;
        command.shadow = shadow;
        commands.push_back(std::move(command));
    }
    [[nodiscard]] bool empty() const noexcept { return commands.empty(); }
};

}  // namespace obsidian::render
