#include "obsidian/assets/font.hpp"

#include <array>
#include <cctype>

namespace obsidian::assets {
namespace {

constexpr std::uint32_t kGlyphWidth = 5;
constexpr std::uint32_t kGlyphHeight = 7;
constexpr std::uint32_t kColumns = 16;
constexpr std::uint32_t kRows = 6;
constexpr std::uint32_t kFirstChar = 32;

// 5x7 glyph rows, '1' = ink. Lowercase maps to uppercase, which keeps the table small without
// making labels unreadable.
struct GlyphSource {
    char code;
    const char* rows[kGlyphHeight];
};

constexpr std::array<GlyphSource, 59> kGlyphs{{
    {' ', {"00000", "00000", "00000", "00000", "00000", "00000", "00000"}},
    {'!', {"00100", "00100", "00100", "00100", "00100", "00000", "00100"}},
    {'"', {"01010", "01010", "00000", "00000", "00000", "00000", "00000"}},
    {'%', {"11001", "11010", "00010", "00100", "01000", "01011", "10011"}},
    {'\'', {"00100", "00100", "00000", "00000", "00000", "00000", "00000"}},
    {'(', {"00010", "00100", "01000", "01000", "01000", "00100", "00010"}},
    {')', {"01000", "00100", "00010", "00010", "00010", "00100", "01000"}},
    {'*', {"00000", "10101", "01110", "11111", "01110", "10101", "00000"}},
    {'+', {"00000", "00100", "00100", "11111", "00100", "00100", "00000"}},
    {',', {"00000", "00000", "00000", "00000", "00110", "00100", "01000"}},
    {'-', {"00000", "00000", "00000", "11111", "00000", "00000", "00000"}},
    {'.', {"00000", "00000", "00000", "00000", "00000", "00110", "00110"}},
    {'/', {"00001", "00010", "00010", "00100", "01000", "01000", "10000"}},
    {'0', {"01110", "10001", "10011", "10101", "11001", "10001", "01110"}},
    {'1', {"00100", "01100", "00100", "00100", "00100", "00100", "01110"}},
    {'2', {"01110", "10001", "00001", "00010", "00100", "01000", "11111"}},
    {'3', {"11111", "00010", "00100", "00010", "00001", "10001", "01110"}},
    {'4', {"00010", "00110", "01010", "10010", "11111", "00010", "00010"}},
    {'5', {"11111", "10000", "11110", "00001", "00001", "10001", "01110"}},
    {'6', {"00110", "01000", "10000", "11110", "10001", "10001", "01110"}},
    {'7', {"11111", "00001", "00010", "00100", "01000", "01000", "01000"}},
    {'8', {"01110", "10001", "10001", "01110", "10001", "10001", "01110"}},
    {'9', {"01110", "10001", "10001", "01111", "00001", "00010", "01100"}},
    {':', {"00000", "00110", "00110", "00000", "00110", "00110", "00000"}},
    {';', {"00000", "00110", "00110", "00000", "00110", "00100", "01000"}},
    {'<', {"00010", "00100", "01000", "10000", "01000", "00100", "00010"}},
    {'=', {"00000", "00000", "11111", "00000", "11111", "00000", "00000"}},
    {'>', {"01000", "00100", "00010", "00001", "00010", "00100", "01000"}},
    {'?', {"01110", "10001", "00001", "00010", "00100", "00000", "00100"}},
    {'A', {"01110", "10001", "10001", "11111", "10001", "10001", "10001"}},
    {'B', {"11110", "10001", "10001", "11110", "10001", "10001", "11110"}},
    {'C', {"01111", "10000", "10000", "10000", "10000", "10000", "01111"}},
    {'D', {"11110", "10001", "10001", "10001", "10001", "10001", "11110"}},
    {'E', {"11111", "10000", "11110", "10000", "10000", "10000", "11111"}},
    {'F', {"11111", "10000", "11110", "10000", "10000", "10000", "10000"}},
    {'G', {"01111", "10000", "10000", "10111", "10001", "10001", "01111"}},
    {'H', {"10001", "10001", "11111", "10001", "10001", "10001", "10001"}},
    {'I', {"11111", "00100", "00100", "00100", "00100", "00100", "11111"}},
    {'J', {"00111", "00010", "00010", "00010", "10010", "10010", "01100"}},
    {'K', {"10001", "10010", "10100", "11000", "10100", "10010", "10001"}},
    {'L', {"10000", "10000", "10000", "10000", "10000", "10000", "11111"}},
    {'M', {"10001", "11011", "10101", "10001", "10001", "10001", "10001"}},
    {'N', {"10001", "11001", "10101", "10011", "10001", "10001", "10001"}},
    {'O', {"01110", "10001", "10001", "10001", "10001", "10001", "01110"}},
    {'P', {"11110", "10001", "10001", "11110", "10000", "10000", "10000"}},
    {'Q', {"01110", "10001", "10001", "10001", "10101", "10010", "01101"}},
    {'R', {"11110", "10001", "10001", "11110", "10100", "10010", "10001"}},
    {'S', {"01111", "10000", "10000", "01110", "00001", "00001", "11110"}},
    {'T', {"11111", "00100", "00100", "00100", "00100", "00100", "00100"}},
    {'U', {"10001", "10001", "10001", "10001", "10001", "10001", "01110"}},
    {'V', {"10001", "10001", "10001", "10001", "10001", "01010", "00100"}},
    {'W', {"10001", "10001", "10001", "10101", "10101", "11011", "10001"}},
    {'X', {"10001", "10001", "01010", "00100", "01010", "10001", "10001"}},
    {'Y', {"10001", "10001", "01010", "00100", "00100", "00100", "00100"}},
    {'Z', {"11111", "00001", "00010", "00100", "01000", "10000", "11111"}},
    {'[', {"01110", "01000", "01000", "01000", "01000", "01000", "01110"}},
    {']', {"01110", "00010", "00010", "00010", "00010", "00010", "01110"}},
    {'_', {"00000", "00000", "00000", "00000", "00000", "00000", "11111"}},
    {'|', {"00100", "00100", "00100", "00100", "00100", "00100", "00100"}},
}};

const GlyphSource* find_glyph(char c) {
    const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (const GlyphSource& glyph : kGlyphs) {
        if (glyph.code == upper) {
            return &glyph;
        }
    }
    return nullptr;
}

}  // namespace

BitmapFont BitmapFont::create_builtin() {
    BitmapFont font;
    font.glyph_width_ = kGlyphWidth;
    font.glyph_height_ = kGlyphHeight;
    font.columns_ = kColumns;
    font.rows_ = kRows;
    const std::uint32_t cell_width = kGlyphWidth + 1;
    const std::uint32_t cell_height = kGlyphHeight + 1;
    font.atlas_ = create_image(kColumns * cell_width, kRows * cell_height, 0x00000000u);
    font.metrics_.resize(128);
    font.bitmap_.assign(static_cast<std::size_t>(kColumns * kRows) * kGlyphWidth * kGlyphHeight, 0);

    // Glyph slots are assigned in ASCII order so the atlas index is `code - 32`.
    for (std::uint32_t code = kFirstChar; code < kFirstChar + kColumns * kRows; ++code) {
        const auto index = static_cast<std::uint32_t>(code - kFirstChar);
        const std::uint32_t cell_x = (index % kColumns) * cell_width;
        const std::uint32_t cell_y = (index / kColumns) * cell_height;
        GlyphMetrics metric;
        metric.index = index;
        metric.advance = kGlyphWidth + 1;
        const GlyphSource* glyph = find_glyph(static_cast<char>(code));
        metric.covered = glyph != nullptr;
        if (glyph != nullptr) {
            for (std::uint32_t row = 0; row < kGlyphHeight; ++row) {
                const char* bits = glyph->rows[row];
                for (std::uint32_t column = 0; column < kGlyphWidth; ++column) {
                    if (bits[column] != '1') {
                        continue;
                    }
                    font.bitmap_[static_cast<std::size_t>(index) * kGlyphWidth * kGlyphHeight +
                                 row * kGlyphWidth + column] = 255;
                    std::uint8_t* texel = font.atlas_.at(cell_x + column, cell_y + row);
                    texel[0] = 255;
                    texel[1] = 255;
                    texel[2] = 255;
                    texel[3] = 255;
                }
            }
        } else {
            // Uncovered code points draw as a hollow box so a missing glyph is visible, not silent.
            for (std::uint32_t row = 0; row < kGlyphHeight; ++row) {
                for (std::uint32_t column = 0; column < kGlyphWidth; ++column) {
                    const bool border = row == 0 || row + 1 == kGlyphHeight || column == 0 ||
                                        column + 1 == kGlyphWidth;
                    if (!border) {
                        continue;
                    }
                    std::uint8_t* texel = font.atlas_.at(cell_x + column, cell_y + row);
                    texel[0] = 255;
                    texel[1] = 255;
                    texel[2] = 255;
                    texel[3] = 255;
                }
            }
        }
        if (code < font.metrics_.size()) {
            font.metrics_[code] = metric;
        }
    }
    return font;
}

const GlyphMetrics& BitmapFont::glyph(char c) const {
    static const GlyphMetrics missing{};
    const auto code = static_cast<unsigned char>(c);
    if (code == 0 || code >= metrics_.size()) {
        return missing;
    }
    return metrics_[code];
}

const std::uint8_t* BitmapFont::glyph_bitmap(char c) const {
    const GlyphMetrics& metric = glyph(c);
    if (!metric.covered) {
        return nullptr;
    }
    return bitmap_.data() + static_cast<std::size_t>(metric.index) * glyph_width_ * glyph_height_;
}

float BitmapFont::measure(std::string_view text, float scale) const {
    float width = 0.0f;
    for (const char c : text) {
        width += static_cast<float>(glyph(c).advance) * scale;
    }
    return width;
}

std::vector<std::string> BitmapFont::wrap(std::string_view text, float max_width,
                                          float scale) const {
    std::vector<std::string> lines;
    std::string current;
    std::string word;
    auto flush_word = [&]() {
        if (word.empty()) {
            return;
        }
        const std::string candidate = current.empty() ? word : current + " " + word;
        if (current.empty() || measure(candidate, scale) <= max_width) {
            current = candidate;
        } else {
            lines.push_back(current);
            current = word;
        }
        word.clear();
    };
    for (const char c : text) {
        if (c == '\n') {
            flush_word();
            lines.push_back(current);
            current.clear();
        } else if (c == ' ') {
            flush_word();
        } else {
            word.push_back(c);
        }
    }
    flush_word();
    if (!current.empty() || lines.empty()) {
        lines.push_back(current);
    }
    return lines;
}

}  // namespace obsidian::assets
