#include <obsidian/ui/text.hpp>
#include <stb_truetype.h>
#include <cmath>
#include <stdexcept>

namespace obsidian::ui {
Font::Font(std::string path) : data_(assets::read_file(path)), info_(new stbtt_fontinfo{}) {
    auto i = static_cast<stbtt_fontinfo*>(info_);
    if (!stbtt_InitFont(i, data_.data(), 0)) {
        delete i;
        info_ = nullptr;
        throw std::runtime_error("invalid font: " + path);
    }
}
Font::~Font() {
    delete static_cast<stbtt_fontinfo*>(info_);
}
Glyph Font::glyph(std::uint32_t c, int size) const {
    auto i = static_cast<stbtt_fontinfo*>(info_);
    const auto index = stbtt_FindGlyphIndex(i, static_cast<int>(c));
    int x0{}, y0{}, x1{}, y1{}, advance{}, lsb{};
    stbtt_GetGlyphBitmapBox(i, index, stbtt_ScaleForPixelHeight(i, float(size)),
                            stbtt_ScaleForPixelHeight(i, float(size)), &x0, &y0, &x1, &y1);
    stbtt_GetGlyphHMetrics(i, index, &advance, &lsb);
    const auto scale = stbtt_ScaleForPixelHeight(i, float(size));
    return {0, 0, x1 - x0, y1 - y0, int(std::round(advance * scale)), x0, y0};
}
std::vector<std::uint8_t> Font::raster(std::uint32_t c, int size, int& width, int& height) const {
    auto i = static_cast<stbtt_fontinfo*>(info_);
    auto g = glyph(c, size);
    width = g.w;
    height = g.h;
    if (!width || !height)
        return {};
    std::vector<std::uint8_t> out(width * height);
    stbtt_MakeGlyphBitmap(
        i, out.data(), width, height, width, stbtt_ScaleForPixelHeight(i, float(size)),
        stbtt_ScaleForPixelHeight(i, float(size)), stbtt_FindGlyphIndex(i, static_cast<int>(c)));
    return out;
}
int Font::advance(std::uint32_t c, int size) const {
    return glyph(c, size).advance;
}
std::vector<std::uint32_t> utf8(std::string_view text) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        auto c = static_cast<unsigned char>(text[i++]);
        if (c < 128)
            out.push_back(c);
        else if ((c & 0xe0) == 0xc0 && i < text.size()) {
            out.push_back(((c & 31) << 6) | (static_cast<unsigned char>(text[i++]) & 63));
        } else if ((c & 0xf0) == 0xe0 && i + 1 < text.size()) {
            auto b = static_cast<unsigned char>(text[i++]),
                 d = static_cast<unsigned char>(text[i++]);
            out.push_back(((c & 15) << 12) | ((b & 63) << 6) | (d & 63));
        } else if ((c & 0xf8) == 0xf0 && i + 2 < text.size()) {
            auto b = static_cast<unsigned char>(text[i++]),
                 d = static_cast<unsigned char>(text[i++]),
                 e = static_cast<unsigned char>(text[i++]);
            out.push_back(((c & 7) << 18) | ((b & 63) << 12) | ((d & 63) << 6) | (e & 63));
        } else
            out.push_back(0xfffd);
    }
    return out;
}
} // namespace obsidian::ui
