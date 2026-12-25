#pragma once

#include <obsidian/assets/assets.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace obsidian::ui {
struct Glyph {
    int x{}, y{}, w{}, h{}, advance{}, left{}, top{};
};
class Font {
  public:
    explicit Font(std::string path);
    ~Font();
    [[nodiscard]] Glyph glyph(std::uint32_t codepoint, int size) const;
    [[nodiscard]] std::vector<std::uint8_t> raster(std::uint32_t codepoint, int size, int& width,
                                                   int& height) const;
    [[nodiscard]] int advance(std::uint32_t codepoint, int size) const;

  private:
    std::vector<std::uint8_t> data_;
    void* info_{};
};
[[nodiscard]] std::vector<std::uint32_t> utf8(std::string_view text);
} // namespace obsidian::ui
