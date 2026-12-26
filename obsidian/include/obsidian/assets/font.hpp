// Text rendering: glyph metrics and a built-in bitmap font.
//
// Pack fonts (TTF inside the resource pack) need a TrueType rasteriser, which is a separate piece
// of work tracked in docs/parity.md. Until it lands, the client ships a 5x7 built-in bitmap font
// covering ASCII 32..126. It is a real font with real metrics: UI text lays out, wraps and aligns
// against it, so the layout code does not change when pack fonts start arriving.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/assets/image.hpp"

namespace obsidian::assets {

struct GlyphMetrics {
    std::uint32_t index = 0;
    std::uint32_t advance = 5;  // pixels at scale 1
    bool covered = false;
};

class BitmapFont {
public:
    // Builds the atlas: one tile per glyph, white glyph on transparent background.
    static BitmapFont create_builtin();

    [[nodiscard]] const Image& atlas() const noexcept { return atlas_; }
    [[nodiscard]] std::uint32_t glyph_width() const noexcept { return glyph_width_; }
    [[nodiscard]] std::uint32_t glyph_height() const noexcept { return glyph_height_; }
    [[nodiscard]] std::uint32_t line_height() const noexcept { return glyph_height_ + 2u; }
    [[nodiscard]] std::uint32_t columns() const noexcept { return columns_; }
    [[nodiscard]] std::uint32_t rows() const noexcept { return rows_; }

    [[nodiscard]] const GlyphMetrics& glyph(char c) const;
    // Pixel width of `text` at the given integer scale (no wrapping).
    [[nodiscard]] float measure(std::string_view text, float scale) const;
    // Splits `text` into lines that fit `max_width` pixels at `scale`, breaking on spaces.
    [[nodiscard]] std::vector<std::string> wrap(std::string_view text, float max_width,
                                                float scale) const;

    [[nodiscard]] const std::uint8_t* glyph_bitmap(char c) const;

private:
    Image atlas_;
    std::uint32_t glyph_width_ = 5;
    std::uint32_t glyph_height_ = 7;
    std::uint32_t columns_ = 16;
    std::uint32_t rows_ = 6;
    std::vector<GlyphMetrics> metrics_;
    std::vector<std::uint8_t> bitmap_;  // 7 rows * 5 columns per glyph, 1 = ink
};

}  // namespace obsidian::assets
