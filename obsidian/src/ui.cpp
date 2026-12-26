#include "obsidian/ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <sstream>

#include "obsidian/json.hpp"

namespace obsidian::ui {
namespace {

// Stroke glyphs in a 6x7 box (x: 0..6, y: 0 baseline .. 7 cap height;
// negative y descends). Format: strokes separated by '|', points by ' '
// as "x,y". This is an original compact stroke font drawn for Obsidian;
// real pack fonts replace it through the same atlas interface.
const std::map<char, const char*>& glyphStrokes() {
    static const std::map<char, const char*> glyphs = {
        {'A', "0,0 3,7 6,0|1.1,2.8 4.9,2.8"},
        {'B', "0,0 0,7 3.4,7 5.4,5.9 5.7,4.3 3.6,3.1 0,3.1 3.6,3.1 5.7,1.9 5.4,0.6 3.4,0 0,0"},
        {'C', "5.8,5.2 4.6,6.5 2.2,6.9 0.9,5.7 0.9,1.6 2.2,0.3 4.6,0.7 5.8,2"},
        {'D', "0,0 0,7 2.9,7 5.3,5.4 5.3,1.8 2.9,0 0,0"},
        {'E', "5.4,7 0,7 0,0 5.4,0|0,3.5 4.4,3.5"},
        {'F', "5.4,7 0,7 0,0|0,3.5 4.4,3.5"},
        {'G', "5.8,2 4.6,0.7 2.2,0.3 0.9,1.6 0.9,5.7 2.2,6.9 4.6,6.5 5.8,5.2 5.8,2.9 3.4,2.9"},
        {'H', "0,0 0,7|6,0 6,7|0,3.5 6,3.5"},
        {'I', "3,0 3,7|1.1,7 4.9,7|1.1,0 4.9,0"},
        {'J', "1.1,7 5,7 5,1.6 3.6,0.2 1.7,0.2 1,1.4"},
        {'K', "0,0 0,7|5.4,7 0.2,3.2|1.9,4.5 5.4,0"},
        {'L', "0,7 0,0 5.4,0"},
        {'M', "0,0 0,7 3,3.9 6,7 6,0"},
        {'N', "0,0 0,7 6,0 6,7"},
        {'O', "3,0.1 1.3,0.9 0.9,3.5 1.3,6.1 3,6.9 4.7,6.1 5.1,3.5 4.7,0.9 3,0.1"},
        {'P', "0,0 0,7 3.8,7 5.6,5.8 5.4,4 3.6,3.1 0,3.1"},
        {'Q', "3,0.1 1.3,0.9 0.9,3.5 1.3,6.1 3,6.9 4.7,6.1 5.1,3.5 4.7,0.9 3,0.1|4,1.6 5.7,0"},
        {'R', "0,0 0,7 3.8,7 5.6,5.8 5.4,4 3.6,3.1 0,3.1|3,3.1 5.6,0"},
        {'S', "5.4,5.7 4,6.9 2.1,6.8 1,5.5 1.6,4.1 3.4,3.2 4.9,2.2 5.1,1 3.8,0.2 2.1,0.3 1,1.3"},
        {'T', "0,7 6,7|3,7 3,0"},
        {'U', "0,7 0,1.3 1.3,0.1 4.7,0.1 6,1.3 6,7"},
        {'V', "0,7 3,0 6,7"},
        {'W', "0,7 1,0 3,3.9 5,0 6,7"},
        {'X', "0,7 6,0|6,7 0,0"},
        {'Y', "0,7 3,3.4 6,7|3,3.4 3,0"},
        {'Z', "0,7 6,7 0,0 6,0"},
        {'a', "4.4,1 2.1,0.2 0.9,1.1 0.9,3.4 2.1,4.5 4.1,4.1 4.4,3.4 4.4,0|0.9,2.2 4.4,2.2"},
        {'b', "0,0 0,7|0,4.4 1.9,4.6 4.3,3.6 4.4,1.2 2.2,0.1 0,0.4"},
        {'c', "4.4,3.7 3,4.5 1.6,4.3 0.9,3 0.9,1.6 1.9,0.3 3.1,0.1 4.4,0.8"},
        {'d', "4.4,0 4.4,7|4.4,4.4 2.4,4.6 1,3.5 0.9,1.2 2.2,0.1 4.4,0.4"},
        {'e', "0,2.2 4.4,2.2|4.4,3.7 3,4.5 1.6,4.3 0.9,3 0.9,1.6 1.9,0.3 3.1,0.1 4.4,0.8"},
        {'f', "3.9,0 3.9,6.4 2.6,7|0.9,4.7 4.1,4.7"},
        {'g', "4.4,1 2.1,0.2 0.9,1.1 0.9,3.4 2.1,4.5 4.1,4.1 4.4,3.4 4.4,0.9 3.9,-1.2 2.1,-1.7 1,-1.1"},
        {'h', "0,0 0,7|0,4.3 1.9,4.5 4.3,3.5 4.4,0"},
        {'i', "2.6,6.9 2.6,6.5|2.6,0 2.6,4.5"},
        {'j', "2.6,6.9 2.6,6.5|4.4,4.5 4.4,0.7 3.4,-1.1 1.8,-1.4 0.9,-0.7"},
        {'k', "0,0 0,7|4.4,4.5 0.9,2.2|2.1,3.1 4.4,0"},
        {'l', "1.6,0 1.6,7"},
        {'m', "0,0 0,4.5 1.7,4.5 2.3,3.2 2.3,0|2.3,4.5 3.7,4.5 4.4,3.4 4.4,0"},
        {'n', "0,0 0,4.5 1.9,4.5 4.4,3.4 4.4,0"},
        {'o', "2.6,0.1 1.3,0.9 0.9,2.3 1.3,3.8 2.6,4.5 3.9,3.8 4.3,2.3 3.9,0.9 2.6,0.1"},
        {'p', "4.4,4.5 0.9,4.3 0.9,-1.9|0.9,4.4 2.4,4.5 4.3,3.5 4.3,1.7 2.4,0.7 0.9,1"},
        {'q', "0,0 0,4.5 1.9,4.5 4.3,3.5 4.4,1.2 2.2,0.1 0,0.4|4.4,1.8 4.4,-1.2 3,-1.8 1.8,-1.2"},
        {'r', "0,0 0,4.5 1.9,4.5 3.4,4 4.3,2.9"},
        {'s', "4.1,3.7 3,4.5 1.9,4.3 1.1,3.1 1.9,2.1 3.1,1.5 3.8,0.8 2.9,0.1 1.7,0.3 1.1,1.1"},
        {'t', "2.6,0 2.6,6.2 1.7,6.9|0.9,4.6 4.2,4.6"},
        {'u', "0.9,4.5 0.9,1.1 2.1,0.1 3.4,0.1 4.4,1.1 4.4,4.5"},
        {'v', "0.9,4.5 2.6,0 4.4,4.5"},
        {'w', "0.9,4.5 1.7,0 2.6,2.7 3.6,0 4.4,4.5"},
        {'x', "0.9,4.5 4.4,0|4.4,4.5 0.9,0"},
        {'y', "0.9,4.5 2.7,1.9 4.4,4.5|2.7,1.9 2.7,0.2 1.9,-1.2 0.9,-1"},
        {'z', "0.9,4.5 4.4,4.5 0.9,0 4.4,0"},
        {'0', "3,0.1 1.4,0.9 1,3.5 1.4,6.1 3,6.9 4.6,6.1 5,3.5 4.6,0.9 3,0.1"},
        {'1', "1.3,5.4 3.2,6.9 3.2,0|1.2,0 5.2,0"},
        {'2', "1.1,5.7 2.3,6.9 4.4,6.7 5.1,5.2 4.4,3.5 1.1,0 5.4,0"},
        {'3', "1.1,6.1 2.8,6.9 4.7,6.1 4.7,4.8 3.5,3.7 1.6,3.5 3.5,3.5 4.9,2.3 4.7,0.9 3,0.1 1.1,0.9"},
        {'4', "4.4,0 4.4,7 1.1,2.5 5.7,2.5"},
        {'5', "5.4,7 1.1,7 1.1,4 3.4,4.5 5.3,3.8 5.7,2 4.7,0.3 2.8,0.1 1.1,0.9"},
        {'6', "5.1,5.7 3.8,6.9 2.1,6.7 1.1,5.4 0.9,2 2.1,0.3 4,0.2 5.1,1.1 5.4,2.4 4.4,3.7 2.6,3.9 1.3,3"},
        {'7', "0.9,7 5.4,7 2.9,0"},
        {'8', "3,6.9 1.6,5.9 1.6,4.8 3,3.9 4.4,4.8 4.4,5.9 3,6.9|1.6,4.8 1.1,3.4 1.6,1.2 3,0.1 4.4,1.2 4.9,3.4 4.4,4.8"},
        {'9', "1.1,1.3 2.3,0.1 4,0.3 4.9,1.6 5.1,5 3.8,6.7 2.1,6.8 0.9,5.9 0.9,4.6 1.9,3.3 3.7,3.1 4.7,4"},
        {'.', "2.8,0.7 3.2,0.7"},
        {',', "3.2,1.3 2.4,0.1"},
        {':', "2.9,5.4 3.1,5.4|2.9,1.2 3.1,1.2"},
        {';', "2.9,5.4 3.1,5.4|3.2,1.3 2.4,0.1"},
        {'!', "3,6.9 3,2.3|2.8,0.7 3.2,0.7"},
        {'?', "1.3,5.7 2.1,6.9 4.1,6.9 5.1,5.7 4.7,4.2 3,3.1 3,1.9|2.8,0.6 3.2,0.6"},
        {'-', "0.9,3.5 5.1,3.5"},
        {'+', "3,5.9 3,1.1|0.9,3.5 5.1,3.5"},
        {'/', "5.4,7 0.9,0"},
        {'\\', "0.9,7 5.4,0"},
        {'(', "4,7 2,5.4 1.1,3.5 2,1.6 4,0"},
        {')', "2,7 4,5.4 4.9,3.5 4,1.6 2,0"},
        {'\'', "3.1,6.9 2.3,5.7"},
        {'"', "1.9,6.9 1.3,5.6|4.1,6.9 3.5,5.6"},
        {'%', "0.9,0 5.1,7|1.7,5.3 1,6 1.7,6.6 2.4,6.1 2.4,5.6 1.7,5.3|3.6,0.4 4.3,1 4.3,2 3.6,2.4 2.9,2 2.9,1 3.6,0.4"},
        {'=', "0.9,4.6 5.1,4.6|0.9,2.4 5.1,2.4"},
        {'<', "5.1,5.9 1.3,3.5 5.1,1.1"},
        {'>', "0.9,5.9 4.7,3.5 0.9,1.1"},
        {'_', "0.9,0 5.1,0"},
        {'*', "3,6.1 3,0.9|1.1,4.9 4.9,2.1|4.9,4.9 1.1,2.1"},
        {'#', "2.1,0 2.1,7|3.9,0 3.9,7|0.6,4.8 5.4,4.8|0.6,2.2 5.4,2.2"},
        {'@', "3,0.3 1.3,1.3 1.3,5.7 3,6.9 4.7,5.7 4.7,1.3 3,0.3 5.4,1.6 5.4,3.4|3,1.9 2.2,2.8 3,3.9 3.8,2.8 3,1.9"},
        {'$', "3,7 3,0|5.3,5.6 3.9,6.8 2.2,6.7 1.1,5.4 1.7,4 3.3,3.1 4.8,2.1 5,1 3.7,0.2 2.2,0.3 1.1,1.3"},
        {'&', "3,6.9 4.7,5.7 4.4,4 3,3.1 1.3,2 1.3,0.9 2.5,0.1 4,0.9 4.4,2.1 3.4,3.4 1.6,5.4 3,6.9|3.4,3.4 5.4,0.6"},
        {'{', "4.4,7 2.6,6.4 2.6,4.4 1.1,3.5 2.6,2.6 2.6,0.6 4.4,0"},
        {'}', "1.6,7 3.4,6.4 3.4,4.4 4.9,3.5 3.4,2.6 3.4,0.6 1.6,0"},
        {'[', "4.4,7 1.6,7 1.6,0 4.4,0"},
        {']', "1.6,7 4.4,7 4.4,0 1.6,0"},
        {'|', "3,0 3,7"},
        {'~', "0.9,3.5 2.2,4.8 3.8,2.2 5.1,3.5"},
        {'^', "0.9,2 3,4.9 5.1,2"},
        {'`', "2.1,6.9 1.3,5.7"},
    };
    return glyphs;
}

std::vector<std::vector<Vec2>> parseStrokes(const char* text) {
    std::vector<std::vector<Vec2>> strokes;
    std::stringstream ss(text);
    std::string token;
    std::vector<Vec2> current;
    auto flushStroke = [&]() {
        if (!current.empty()) strokes.push_back(current);
        current.clear();
    };
    while (ss >> token) {
        if (token == "|") { flushStroke(); continue; }
        // tokens may contain embedded '|' when no spaces surround it
        std::stringstream ts(token);
        std::string piece;
        while (std::getline(ts, piece, '|')) {
            size_t comma = piece.find(',');
            if (comma == std::string::npos) continue;
            float x = std::stof(piece.substr(0, comma));
            float y = std::stof(piece.substr(comma + 1));
            current.push_back({x, y});
        }
        // crude separator detection: original format uses spaces around '|'
        if (token.find('|') != std::string::npos) flushStroke();
    }
    // Re-parse robustly: split raw text on '|'
    strokes.clear();
    std::string raw(text);
    size_t start = 0;
    while (start <= raw.size()) {
        size_t bar = raw.find('|', start);
        std::string chunk = raw.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
        std::vector<Vec2> stroke;
        std::stringstream cs(chunk);
        std::string pt;
        while (cs >> pt) {
            size_t comma = pt.find(',');
            if (comma == std::string::npos) continue;
            stroke.push_back({std::stof(pt.substr(0, comma)), std::stof(pt.substr(comma + 1))});
        }
        if (!stroke.empty()) strokes.push_back(std::move(stroke));
        if (bar == std::string::npos) break;
        start = bar + 1;
    }
    return strokes;
}

float segmentDistance(Vec2 p, Vec2 a, Vec2 b) {
    Vec2 ab{b.x - a.x, b.y - a.y};
    Vec2 ap{p.x - a.x, p.y - a.y};
    float len2 = ab.x * ab.x + ab.y * ab.y;
    float t = len2 > 0.0F ? clampf((ap.x * ab.x + ap.y * ab.y) / len2, 0.0F, 1.0F) : 0.0F;
    Vec2 proj{a.x + ab.x * t, a.y + ab.y * t};
    float dx = p.x - proj.x, dy = p.y - proj.y;
    return std::sqrt(dx * dx + dy * dy);
}

Color scaleAlpha(Color c, float mul) {
    return {c.r, c.g, c.b, uint8_t(clampf(float(c.a) * mul, 0.0F, 255.0F))};
}

Color blendOver(Color dst, Color src) {
    float sa = float(src.a) / 255.0F;
    float da = float(dst.a) / 255.0F;
    float outA = sa + da * (1.0F - sa);
    if (outA <= 0.0F) return {0, 0, 0, 0};
    auto chan = [&](uint8_t s, uint8_t d) {
        return uint8_t(clampf((float(s) * sa + float(d) * da * (1.0F - sa)) / outA, 0.0F, 255.0F));
    };
    return {chan(src.r, dst.r), chan(src.g, dst.g), chan(src.b, dst.b), uint8_t(outA * 255.0F)};
}

uint32_t crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFF'FFFFu;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFF'FFFFu;
}

uint32_t adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void appendU32Be(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v >> 24));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void appendChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    appendU32Be(out, uint32_t(data.size()));
    size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    uint32_t crc = crc32(out.data() + typePos, 4 + data.size());
    appendU32Be(out, crc);
}

// ---- JSON-UI helpers --------------------------------------------------------

float sizeValue(const json::Value& v, float parentSize, float remPx, bool& ok) {
    ok = true;
    if (v.type == json::Value::Type::Number) return float(v.number) * remPx;
    if (v.type == json::Value::Type::String) {
        const std::string& s = v.str;
        try {
            if (!s.empty() && s.back() == '%') return std::stof(s.substr(0, s.size() - 1)) / 100.0F * parentSize;
            if (s.size() > 3 && s.ends_with("rem")) return std::stof(s.substr(0, s.size() - 3)) * remPx;
            if (s.size() > 2 && s.ends_with("px")) return std::stof(s.substr(0, s.size() - 2));
            return std::stof(s) * remPx;
        } catch (...) {
            ok = false;
            return 0.0F;
        }
    }
    ok = false;
    return 0.0F;
}

std::pair<float, float> anchorFraction(std::string_view name) {
    if (name == "center") return {0.5F, 0.5F};
    if (name == "top_center") return {0.5F, 0.0F};
    if (name == "bottom_center") return {0.5F, 1.0F};
    if (name == "left_middle") return {0.0F, 0.5F};
    if (name == "right_middle") return {1.0F, 0.5F};
    if (name == "top_left") return {0.0F, 0.0F};
    if (name == "top_right") return {1.0F, 0.0F};
    if (name == "bottom_left") return {0.0F, 1.0F};
    if (name == "bottom_right") return {1.0F, 1.0F};
    return {0.0F, 0.0F};
}

Color colorValue(const json::Value* v, Color fallback) {
    if (v == nullptr || v->type != json::Value::Type::Array || v->array.size() < 3) return fallback;
    auto chan = [&](size_t i, uint8_t fb) {
        if (i >= v->array.size() || v->array[i].type != json::Value::Type::Number) return fb;
        return uint8_t(clampf(float(v->array[i].number) * 255.0F, 0.0F, 255.0F));
    };
    uint8_t a = v->array.size() > 3 ? chan(3, fallback.a) : fallback.a;
    return {chan(0, fallback.r), chan(1, fallback.g), chan(2, fallback.b), a};
}

} // namespace

// ---- Glyph page -------------------------------------------------------------

Rect2f GlyphPage::uvFor(char c) const {
    int index = int(uint8_t(c)) - 32;
    if (c < 32 || c > 126) index = 95; // fallback box slot
    int col = index % kGlyphColumns;
    int row = index / kGlyphColumns;
    return {float(col * kGlyphCellW) / float(width), float(row * kGlyphCellH) / float(height),
            float(kGlyphCellW) / float(width), float(kGlyphCellH) / float(height)};
}

GlyphPage buildGlyphPage() {
    GlyphPage page;
    page.coverage.assign(size_t(page.width) * size_t(page.height), 0);
    const auto& glyphs = glyphStrokes();
    // Glyph box mapping inside the cell: x[-1..7] -> [0..64], y[-2..8] -> [80..0].
    constexpr float kPxPerUnit = 8.0F;
    auto drawGlyph = [&](char c, int col, int row) {
        auto it = glyphs.find(c);
        std::vector<std::vector<Vec2>> strokes;
        if (it == glyphs.end()) {
            strokes = parseStrokes("0.4,0.4 5.6,0.4 5.6,6.6 0.4,6.6 0.4,0.4");
        } else {
            strokes = parseStrokes(it->second);
        }
        int x0 = col * kGlyphCellW, y0 = row * kGlyphCellH;
        // Precompute pixel-space segments.
        struct Seg { Vec2 a, b; };
        std::vector<Seg> segs;
        for (const auto& stroke : strokes) {
            if (stroke.size() == 1) {
                Vec2 p{(stroke[0].x + 1.0F) * kPxPerUnit, (8.0F - stroke[0].y) * kPxPerUnit};
                segs.push_back({p, {p.x + 0.01F, p.y}});
                continue;
            }
            for (size_t i = 1; i < stroke.size(); ++i) {
                Vec2 a{(stroke[i - 1].x + 1.0F) * kPxPerUnit, (8.0F - stroke[i - 1].y) * kPxPerUnit};
                Vec2 b{(stroke[i].x + 1.0F) * kPxPerUnit, (8.0F - stroke[i].y) * kPxPerUnit};
                segs.push_back({a, b});
            }
        }
        constexpr float kRadius = 3.6F;
        constexpr float kFalloff = 5.0F;
        for (int py = 0; py < kGlyphCellH; ++py) {
            for (int px = 0; px < kGlyphCellW; ++px) {
                Vec2 p{float(px) + 0.5F, float(py) + 0.5F};
                float best = 1e9F;
                for (const auto& seg : segs) best = std::min(best, segmentDistance(p, seg.a, seg.b));
                float coverage = clampf((kRadius + kFalloff - best) / kFalloff, 0.0F, 1.0F);
                // Sharpen slightly so stems read at small sizes.
                coverage = std::pow(coverage, 0.8F);
                uint8_t value = uint8_t(coverage * 255.0F);
                page.coverage[size_t(y0 + py) * size_t(page.width) + size_t(x0 + px)] = value;
            }
        }
    };
    for (int i = 0; i < 95; ++i) {
        char c = char(32 + i);
        if (c == ' ') continue;
        drawGlyph(c, i % kGlyphColumns, i / kGlyphColumns);
    }
    drawGlyph('?', 95 % kGlyphColumns, 95 / kGlyphColumns); // fallback slot 95
    return page;
}

float textWidth(std::string_view text, float sizePx) {
    float unit = sizePx / 7.0F;
    return float(text.size()) * 6.5F * unit;
}

float textHeight(float sizePx) { return sizePx; }

// ---- DrawBuilder ------------------------------------------------------------

void DrawBuilder::beginBatch(uint16_t page, BlendMode blend) {
    if (batchOpen_ && !list_.batches.empty()) {
        Batch& last = list_.batches.back();
        if (last.texturePage == page && last.blend == blend && last.clip.x == clip_.x &&
            last.clip.y == clip_.y && last.clip.w == clip_.w && last.clip.h == clip_.h)
            return;
    }
    Batch batch;
    batch.texturePage = page;
    batch.clip = clip_;
    batch.blend = blend;
    batch.indexRangeBegin = uint32_t(list_.indices.size());
    batch.indexRangeCount = 0;
    list_.batches.push_back(batch);
    batchOpen_ = true;
}

void DrawBuilder::emitQuad(const Vertex* v4, const Rect2f& uvRect, uint16_t page, uint32_t styleFlags) {
    (void)uvRect;
    (void)styleFlags;
    uint32_t base = uint32_t(list_.vertices.size());
    for (int i = 0; i < 4; ++i) list_.vertices.push_back(v4[i]);
    list_.indices.insert(list_.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    if (!list_.batches.empty()) list_.batches.back().indexRangeCount += 6;
    (void)page;
}

namespace {
Vertex makeVertex(float x, float y, float u, float v, Color color, uint32_t styleFlags) {
    Vertex vt;
    vt.posX = x;
    vt.posY = y;
    vt.clipZ = 0.0F;
    vt.clipW = 1.0F;
    vt.u = u;
    vt.v = v;
    vt.color = color;
    vt.styleFlags = styleFlags;
    return vt;
}
} // namespace

void DrawBuilder::quad(Rect2f rect, Color color, float opacity) {
    if (rect.empty()) return;
    beginBatch(1, BlendMode::Normal);
    Color c = scaleAlpha(color, opacity);
    Vertex v[4] = {
        makeVertex(rect.x, rect.y, 0.0F, 0.0F, c, 0),
        makeVertex(rect.right(), rect.y, 1.0F, 0.0F, c, 0),
        makeVertex(rect.right(), rect.bottom(), 1.0F, 1.0F, c, 0),
        makeVertex(rect.x, rect.bottom(), 0.0F, 1.0F, c, 0),
    };
    emitQuad(v, {}, 1, 0);
}

void DrawBuilder::textured(Rect2f rect, Rect2f uvRect, uint16_t page, Color tint, uint32_t styleFlags) {
    if (rect.empty()) return;
    BlendMode blend = (styleFlags & (1u << 9)) ? BlendMode::Additive : BlendMode::Normal;
    beginBatch(page, blend);
    Vertex v[4] = {
        makeVertex(rect.x, rect.y, uvRect.x, uvRect.y, tint, styleFlags),
        makeVertex(rect.right(), rect.y, uvRect.x + uvRect.w, uvRect.y, tint, styleFlags),
        makeVertex(rect.right(), rect.bottom(), uvRect.x + uvRect.w, uvRect.y + uvRect.h, tint, styleFlags),
        makeVertex(rect.x, rect.bottom(), uvRect.x, uvRect.y + uvRect.h, tint, styleFlags),
    };
    emitQuad(v, uvRect, page, styleFlags);
}

void DrawBuilder::border(Rect2f rect, Color color) {
    float t = 1.0F;
    quad({rect.x, rect.y, rect.w, t}, color);
    quad({rect.x, rect.bottom() - t, rect.w, t}, color);
    quad({rect.x, rect.y, t, rect.h}, color);
    quad({rect.right() - t, rect.y, t, rect.h}, color);
}

void DrawBuilder::text(std::string_view text, Vec2 origin, float sizePx, Color color, bool shadow) {
    if (text.empty() || sizePx <= 0.0F) return;
    float unit = sizePx / 7.0F;
    // Cell maps x[-1..7] (8 units) and y[-2..8] (10 units).
    float glyphW = 8.0F * unit;
    float glyphH = 10.0F * unit;
    float penX = origin.x;
    auto drawPass = [&](Vec2 at, Color c) {
        float px = penX;
        for (char ch8 : text) {
            unsigned char uch = static_cast<unsigned char>(ch8);
            char glyph = uch >= 32 && uch <= 126 ? char(uch) : '?';
            if (glyph != ' ') {
                GlyphPage probe;
                Rect2f uv = probe.uvFor(glyph);
                Rect2f rect{px - unit, at.y, glyphW, glyphH};
                textured(rect, uv, 0, scaleAlpha(c, 1.0F),
                         kStyleFontSdf | kStyleBilinear);
            }
            px += 6.5F * unit;
        }
    };
    if (shadow) drawPass({origin.x + sizePx * 0.045F, origin.y + sizePx * 0.045F}, theme::kTextShadow);
    // Textured() bakes tint per-vertex; shadow pass above needs its color:
    // emulate by drawing shadow with the shadow color through a second call.
    drawPass(origin, color);
}

void DrawBuilder::textCentered(std::string_view text, Rect2f bounds, float sizePx, Color color, bool shadow) {
    float w = textWidth(text, sizePx);
    float x = bounds.x + (bounds.w - w) * 0.5F;
    float y = bounds.y + (bounds.h - sizePx) * 0.5F;
    this->text(text, {x, y}, sizePx, color, shadow);
}

// ---- OreUI primitives -------------------------------------------------------

void paintRaisedButton(DrawBuilder& builder, Rect2f bounds, const theme::Role& role, bool pressed) {
    Color fill = pressed ? role.pressed : role.fill;
    float depth = std::max(2.0F, bounds.h * 0.08F);
    // Elevated bottom strip.
    builder.quad({bounds.x, bounds.bottom() - depth, bounds.w, depth}, role.shadow);
    float sink = pressed ? depth * 0.6F : 0.0F;
    Rect2f face{bounds.x, bounds.y + sink, bounds.w, bounds.h - depth - sink};
    builder.quad(face, fill);
    // Speculars: bright top edge and left edge.
    float t = std::max(1.0F, bounds.h * 0.03F);
    builder.quad({face.x, face.y, face.w, t}, role.specularA);
    builder.quad({face.x, face.y + t, t, face.h - t}, role.specularB);
    // One-texel border.
    builder.border(face, role.border);
    (void)pressed;
}

void paintPanel(DrawBuilder& builder, Rect2f bounds, Color fill) {
    builder.quad(bounds, fill);
    builder.border(bounds, theme::kBorder);
}

// ---- OreUI home -------------------------------------------------------------

std::vector<HitRect> paintHome(DrawList& list, Vec2 size, float remPx, const HomeView& view,
                               const HomeState& state, uint64_t revision) {
    list.clear();
    DrawBuilder builder(list, revision);
    std::vector<HitRect> hits;
    float rem = remPx > 0.0F ? remPx : 5.0F;

    // Backdrop dim (home.rs overlays black at alpha 96 over the panorama).
    builder.quad({0, 0, size.x, size.y}, Color::rgba(0x000000, 96));

    // Header strip.
    float headerH = theme::kHeaderHeightRem * rem;
    builder.quad({0, 0, size.x, headerH}, Color::rgb(0x242425));
    builder.quad({0, headerH - std::max(1.0F, rem * 0.16F), size.x, std::max(1.0F, rem * 0.16F)},
                 Color::rgba(0xffffff, 26));
    builder.text(kProductName, {rem * 2.0F, headerH * 0.22F}, rem * 2.2F, theme::kText, true);
    std::string accountLabel = view.signedIn ? view.playerName : "Sign in";
    float accountW = textWidth(accountLabel, rem * 1.8F);
    builder.text(accountLabel, {size.x - accountW - rem * 2.0F, headerH * 0.3F}, rem * 1.8F,
                 view.signedIn ? theme::kText : theme::kTextDimmest, true);

    bool compact = size.x < rem * 60.0F;
    float gap = rem * 2.0F;
    float panelW = std::min(size.x * 0.92F, rem * 108.0F);
    float panelH = rem * 40.0F;
    float groupTop = headerH + std::max(rem * 4.0F, (size.y - headerH - panelH) * 0.32F);
    float left = (size.x - panelW) * 0.5F;

    // Logo.
    float logoSize = rem * 7.0F;
    builder.textCentered(kProductName, {left, groupTop, panelW, logoSize}, logoSize, theme::kText, true);
    float top = groupTop + logoSize + gap * 1.4F;
    float bottom = top + panelH;

    struct ActionItem { const char* label; MenuAction action; const theme::Role* role; };
    std::vector<ActionItem> actions = {
        {"Play", MenuAction::Play, &theme::kPrimary},
        {"Create New World", MenuAction::CreateWorld, &theme::kSecondary},
        {"Browse Worlds", MenuAction::Worlds, &theme::kNeutral},
        {"Settings", MenuAction::Settings, &theme::kNeutral},
        {"Marketplace", MenuAction::Marketplace, &theme::kNeutral},
        {view.signedIn ? "Sign Out" : "Sign In", view.signedIn ? MenuAction::SignOut : MenuAction::SignIn,
         &theme::kSecondary},
    };

    float actionsW = compact ? panelW : panelW * 0.59F;
    Rect2f actionsPanel{left, top, actionsW, panelH};
    paintPanel(builder, actionsPanel, Color::rgb(0x313233));

    float pad = rem * 2.0F;
    float btnGap = rem * 1.2F;
    float btnH = theme::kButtonHeightRem * rem;
    int count = int(actions.size());
    float stackH = float(count) * btnH + float(count - 1) * btnGap;
    float cursorY = top + (panelH - stackH) * 0.5F;
    for (int i = 0; i < count; ++i) {
        Rect2f bounds{left + pad, cursorY, actionsW - pad * 2.0F, btnH};
        bool hovered = state.hovered == i;
        bool focused = state.focused == i;
        const theme::Role& role = *actions[i].role;
        theme::Role visual = role;
        if (hovered) visual.fill = role.hovered;
        bool pressed = hovered;
        paintRaisedButton(builder, bounds, visual, pressed);
        builder.textCentered(actions[i].label, bounds, rem * 2.0F, role.text, true);
        if (focused) {
            builder.border({bounds.x - 2.0F, bounds.y - 2.0F, bounds.w + 4.0F, bounds.h + 4.0F},
                           Color::rgb(0xffffff));
        }
        hits.push_back({actions[i].action, bounds, true});
        cursorY += btnH + btnGap;
    }

    if (!compact) {
        Rect2f preview{left + actionsW + gap, top, panelW - actionsW - gap, panelH};
        paintPanel(builder, preview, Color::rgb(0x313233));
        float avatarSize = std::min(preview.w * 0.42F, rem * 12.0F);
        Rect2f avatar{preview.x + (preview.w - avatarSize) * 0.5F, preview.y + rem * 4.0F, avatarSize, avatarSize};
        builder.quad(avatar, Color::rgb(0x3f8f7a)); // placeholder skin block tones
        builder.quad({avatar.x, avatar.y, avatar.w, avatar.h * 0.38F}, Color::rgb(0xc89878));
        builder.quad({avatar.x + avatar.w * 0.3F, avatar.y + avatar.h * 0.14F, avatar.w * 0.12F, avatar.h * 0.1F},
                     Color::rgb(0x2b2b2b));
        builder.quad({avatar.x + avatar.w * 0.58F, avatar.y + avatar.h * 0.14F, avatar.w * 0.12F, avatar.h * 0.1F},
                     Color::rgb(0x2b2b2b));
        std::string name = view.signedIn && !view.playerName.empty() ? view.playerName : "Guest";
        builder.textCentered(name, {preview.x, avatar.bottom() + rem * 2.0F, preview.w, rem * 2.4F},
                             rem * 2.2F, theme::kText, true);
        builder.textCentered(view.signedIn ? "Signed in" : "Offline",
                             {preview.x, avatar.bottom() + rem * 5.0F, preview.w, rem * 1.8F},
                             rem * 1.8F, theme::kTextDimmest, false);
    }

    // Update notice.
    if (view.updateAvailable) {
        float w = textWidth("Update available", rem * 1.8F) + rem * 3.0F;
        Rect2f notice{size.x - w - rem * 2.0F, headerH + rem * 2.0F, w, rem * 3.6F};
        paintRaisedButton(builder, notice, theme::kSecondary, false);
        builder.textCentered("Update available", notice, rem * 1.8F, theme::kTextDark, false);
    }

    // Footer version line.
    std::string app = std::string(kProductName) + " " + kProductVersion;
    std::string game = "Minecraft " + std::string(kBedrockGameVersion) + " / Protocol " +
                       std::to_string(kBedrockProtocol);
    std::string footer = compact ? app : app + "  /  " + game;
    builder.textCentered(footer, {left, bottom + gap, panelW, rem * 2.0F}, rem * 1.6F,
                         theme::kTextDimmest, false);
    if (compact) {
        builder.textCentered(game, {left, bottom + gap + rem * 2.2F, panelW, rem * 2.0F},
                             rem * 1.6F, theme::kTextDimmest, false);
    }
    return hits;
}

// ---- JSON-UI ----------------------------------------------------------------

namespace {

struct JsonLayout {
    DrawBuilder& builder;
    Vec2 viewport;
    float remPx;
    const JsonVars& vars;
    std::vector<HitRect>& hits;

    [[nodiscard]] std::pair<float, float> resolveSize(const json::Value& control, Vec2 parentSize) const {
        bool ok = true;
        float w = parentSize.x, h = parentSize.y;
        if (const json::Value* s = control.find("size")) {
            if (s->type == json::Value::Type::Array && s->array.size() >= 2) {
                w = sizeValue(s->array[0], parentSize.x, remPx, ok);
                h = sizeValue(s->array[1], parentSize.y, remPx, ok);
            }
        }
        return {w, h};
    }

    [[nodiscard]] Vec2 resolveOffset(const json::Value& control) const {
        const json::Value* o = control.find("offset");
        if (o == nullptr || o->type != json::Value::Type::Array || o->array.size() < 2) return {};
        bool ok = true;
        return {sizeValue(o->array[0], 0.0F, remPx, ok), sizeValue(o->array[1], 0.0F, remPx, ok)};
    }

    [[nodiscard]] std::string resolveText(const json::Value& control) const {
        const json::Value* t = control.find("text");
        if (t == nullptr) return {};
        if (t->type == json::Value::Type::String) {
            const std::string& s = t->str;
            if (!s.empty() && s.front() == '#') {
                auto it = vars.strings.find(s);
                return it != vars.strings.end() ? it->second : std::string{};
            }
            if (!s.empty() && s.front() == '$') {
                auto it = vars.strings.find(s.substr(1));
                return it != vars.strings.end() ? it->second : s;
            }
            return s;
        }
        return {};
    }

    void paint(const json::Value& control, Rect2f parentBounds) {
        std::string type = control.getString("type", "panel");
        if (const json::Value* visible = control.find("visible")) {
            if (visible->type == json::Value::Type::Bool && !visible->boolean) return;
        }
        auto [w, h] = resolveSize(control, {parentBounds.w, parentBounds.h});
        std::string anchorFrom = control.getString("anchor_from", "top_left");
        std::string anchorTo = control.getString("anchor_to", anchorFrom);
        auto [fx, fy] = anchorFraction(anchorFrom);
        auto [tx, ty] = anchorFraction(anchorTo);
        Vec2 offset = resolveOffset(control);
        Rect2f bounds{parentBounds.x + fx * parentBounds.w - tx * w + offset.x,
                      parentBounds.y + fy * parentBounds.h - ty * h + offset.y, w, h};

        Color color = colorValue(control.find("color"), {255, 255, 255, 255});
        if (const json::Value* bg = control.find("background")) {
            Color bgColor = colorValue(bg, color);
            builder.quad(bounds, bgColor);
        }

        if (type == "image") {
            std::string texture = control.getString("texture");
            if (texture.find("white") != std::string::npos || texture.empty()) {
                builder.quad(bounds, color);
            } else {
                // Texture pages beyond the UI pages are supplied by the pack
                // atlas in production; here the rect is tinted with any
                // declared color so layout remains verifiable.
                builder.quad(bounds, color);
            }
        } else if (type == "label") {
            std::string text = resolveText(control);
            float fontSize = remPx * 2.0F;
            if (const json::Value* fs = control.find("font_size"))
                fontSize = float(fs->number) * remPx * 0.8F;
            bool centered = control.getString("text_alignment", "left") == "center";
            if (centered) builder.textCentered(text, bounds, fontSize, color, false);
            else builder.text(text, {bounds.x, bounds.y}, fontSize, color, false);
        } else if (type == "button") {
            paintRaisedButton(builder, bounds, theme::kSecondary, false);
            std::string text = resolveText(control);
            if (text.empty()) {
                if (const json::Value* label = control.find("label")) text = resolveText(*label);
            }
            builder.textCentered(text, bounds, remPx * 2.0F, theme::kTextDark, false);
            std::string actionName;
            if (const json::Value* mappings = control.find("button_mappings")) {
                if (mappings->type == json::Value::Type::Array && !mappings->array.empty()) {
                    actionName = mappings->array.front().getString("to_button_id");
                    if (actionName.empty()) actionName = mappings->array.front().getString("pressed_button_name");
                }
            }
            MenuAction action = MenuAction::None;
            if (actionName == "play") action = MenuAction::Play;
            else if (actionName == "settings") action = MenuAction::Settings;
            else if (actionName == "back") action = MenuAction::Back;
            hits.push_back({action, bounds, true});
        } else if (type == "edit_box") {
            builder.quad(bounds, Color::rgb(0x1e1e1f));
            builder.border(bounds, theme::kTextDimmest);
            std::string text = resolveText(control);
            builder.text(text, {bounds.x + remPx, bounds.y + bounds.h * 0.25F}, remPx * 1.8F, theme::kText, false);
        }

        const json::Value* children = control.find("controls");
        if (children == nullptr) return;
        std::vector<const json::Value*> kids;
        if (children->type == json::Value::Type::Array) {
            for (const auto& child : children->array) {
                if (child.type == json::Value::Type::Object && !child.object.empty())
                    kids.push_back(&child.object.front().second);
                else
                    kids.push_back(&child);
            }
        }
        if (type == "stack_panel") {
            std::string orientation = control.getString("orientation", "vertical");
            float cursor = orientation == "vertical" ? bounds.y : bounds.x;
            for (const json::Value* kid : kids) {
                auto [kw, kh] = resolveSize(*kid, {bounds.w, bounds.h});
                Rect2f slot = bounds;
                if (orientation == "vertical") { slot.y = cursor; slot.h = kh; cursor += kh; }
                else { slot.x = cursor; slot.w = kw; cursor += kw; }
                paint(*kid, slot);
            }
        } else if (type == "stack_grid") {
            std::string orientation = control.getString("orientation", "vertical");
            int perRow = int(control.getNumber("max_items_per_row", 1));
            int perCol = int(control.getNumber("max_items_per_column", 1000000));
            if (perRow < 1) perRow = 1;
            if (perCol < 1) perCol = 1;
            float cellW = orientation == "horizontal" ? bounds.w / float(perRow) : (bounds.w / float(perCol));
            float cellH = orientation == "horizontal" ? bounds.h / float(perCol) : (bounds.h / float(perRow));
            // Vertical stacks lay items down columns of `perRow` rows-worth;
            // the simplified grid below matches the fixture dumps.
            int index = 0;
            for (const json::Value* kid : kids) {
                int colIndex = 0, rowIndex = 0;
                if (orientation == "horizontal") {
                    colIndex = index % perRow;
                    rowIndex = index / perRow;
                } else {
                    rowIndex = index % perRow;
                    colIndex = index / perRow;
                    if (colIndex >= perCol) { colIndex = perCol - 1; }
                }
                Rect2f cell{bounds.x + float(colIndex) * cellW, bounds.y + float(rowIndex) * cellH,
                            orientation == "horizontal" ? cellW : bounds.w,
                            orientation == "horizontal" ? bounds.h : cellH};
                if (orientation == "vertical") cell.w = bounds.w;
                else cell.h = bounds.h;
                paint(*kid, cell);
                ++index;
            }
        } else if (type == "grid") {
            int cols = 1, rows = 1;
            if (const json::Value* dims = control.find("grid_dimensions")) {
                if (dims->type == json::Value::Type::Array && dims->array.size() >= 2) {
                    cols = std::max(1, int(dims->array[0].number));
                    rows = std::max(1, int(dims->array[1].number));
                }
            }
            float cellW = bounds.w / float(cols), cellH = bounds.h / float(rows);
            int index = 0;
            for (const json::Value* kid : kids) {
                int colIndex = index % cols, rowIndex = index / cols;
                Rect2f cell{bounds.x + float(colIndex) * cellW, bounds.y + float(rowIndex) * cellH, cellW, cellH};
                paint(*kid, cell);
                ++index;
            }
        } else {
            for (const json::Value* kid : kids) paint(*kid, bounds);
        }
    }
};

} // namespace

JsonUiResult paintJsonUi(std::string_view jsonText, Vec2 size, float remPx, const JsonVars& vars, uint64_t revision) {
    JsonUiResult result;
    auto root = json::parse(jsonText);
    if (!root || root->type != json::Value::Type::Object) {
        result.error = "json-ui: document is not an object";
        return result;
    }
    const json::Value* control = &*root;
    if (const json::Value* inner = root->find("root")) control = inner;
    DrawBuilder builder(result.list, revision);
    JsonLayout layout{builder, size, remPx > 0.0F ? remPx : 5.0F, vars, result.hits};
    layout.paint(*control, {0, 0, size.x, size.y});
    result.ok = true;
    return result;
}

// ---- Rasterizer -------------------------------------------------------------

namespace {

Color samplePage(const Image& page, const GlyphPage* glyphs, uint16_t pageIndex, float u, float v) {
    if (pageIndex == 0 && glyphs != nullptr) {
        float x = clampf(u * float(glyphs->width) - 0.5F, 0.0F, float(glyphs->width - 1));
        float y = clampf(v * float(glyphs->height) - 0.5F, 0.0F, float(glyphs->height - 1));
        int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        int x1 = std::min(x0 + 1, glyphs->width - 1), y1 = std::min(y0 + 1, glyphs->height - 1);
        float fx = x - float(x0), fy = y - float(y0);
        auto at = [&](int ax, int ay) { return float(glyphs->coverage[size_t(ay) * size_t(glyphs->width) + size_t(ax)]) / 255.0F; };
        float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
        float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
        float cov = top + (bottom - top) * fy;
        return {255, 255, 255, uint8_t(clampf(cov, 0.0F, 1.0F) * 255.0F)};
    }
    if (pageIndex == 1 || page.width == 0) return {255, 255, 255, 255};
    float x = clampf(u * float(page.width) - 0.5F, 0.0F, float(page.width - 1));
    float y = clampf(v * float(page.height) - 0.5F, 0.0F, float(page.height - 1));
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    int x1 = std::min(x0 + 1, page.width - 1), y1 = std::min(y0 + 1, page.height - 1);
    float fx = x - float(x0), fy = y - float(y0);
    auto lerpC = [&](float a, float b) { return a + (b - a) * fx; };
    Color out;
    auto chan = [&](int c) {
        float top = lerpC(float(page.pixel(x0, y0).r), float(page.pixel(x1, y0).r));
        float bottom = lerpC(float(page.pixel(x0, y1).r), float(page.pixel(x1, y1).r));
        (void)c;
        return top + (bottom - top) * fy;
    };
    out.r = uint8_t(chan(0));
    out.g = uint8_t([&] {
        float top = lerpC(float(page.pixel(x0, y0).g), float(page.pixel(x1, y0).g));
        float bottom = lerpC(float(page.pixel(x0, y1).g), float(page.pixel(x1, y1).g));
        return top + (bottom - top) * fy;
    }());
    out.b = uint8_t([&] {
        float top = lerpC(float(page.pixel(x0, y0).b), float(page.pixel(x1, y0).b));
        float bottom = lerpC(float(page.pixel(x0, y1).b), float(page.pixel(x1, y1).b));
        return top + (bottom - top) * fy;
    }());
    out.a = uint8_t([&] {
        float top = lerpC(float(page.pixel(x0, y0).a), float(page.pixel(x1, y0).a));
        float bottom = lerpC(float(page.pixel(x0, y1).a), float(page.pixel(x1, y1).a));
        return top + (bottom - top) * fy;
    }());
    return out;
}

} // namespace

Image rasterize(const DrawList& list, int width, int height, const std::vector<Image>& pages, Color clear) {
    Image fb;
    fb.width = width;
    fb.height = height;
    fb.rgba.assign(size_t(width) * size_t(height) * 4, 0);
    for (int i = 0; i < width * height; ++i) {
        fb.rgba[size_t(i) * 4] = clear.r;
        fb.rgba[size_t(i) * 4 + 1] = clear.g;
        fb.rgba[size_t(i) * 4 + 2] = clear.b;
        fb.rgba[size_t(i) * 4 + 3] = clear.a;
    }
    GlyphPage glyphs = buildGlyphPage();
    static Image emptyPage;
    auto pageFor = [&](uint16_t index) -> const Image& {
        if (index < pages.size()) return pages[index];
        return emptyPage;
    };

    for (const Batch& batch : list.batches) {
        const Image& page = pageFor(batch.texturePage);
        for (uint32_t t = 0; t + 1 < batch.indexRangeCount; t += 3) {
            uint32_t i0 = batch.indexRangeBegin + t;
            uint32_t i1 = i0 + 1, i2 = i0 + 2;
            if (i2 >= list.indices.size()) break;
            // Gather the quad from the two triangles' bounding box: use the
            // union of the six referenced vertices (they form one quad).
            float minX = 1e9F, minY = 1e9F, maxX = -1e9F, maxY = -1e9F;
            const Vertex* verts[3] = {&list.vertices[list.indices[i0]], &list.vertices[list.indices[i1]],
                                      &list.vertices[list.indices[i2]]};
            for (const Vertex* v : verts) {
                minX = std::min(minX, v->posX / v->clipW);
                minY = std::min(minY, v->posY / v->clipW);
                maxX = std::max(maxX, v->posX / v->clipW);
                maxY = std::max(maxY, v->posY / v->clipW);
            }
            if (t % 6 != 0) continue; // rasterise each quad once (first triangle)
            // Expand to the full quad using the second triangle.
            if (i2 + 3 < list.indices.size() && batch.indexRangeCount >= t + 6) {
                for (uint32_t k = i0 + 3; k < i0 + 6 && k < list.indices.size(); ++k) {
                    const Vertex& v = list.vertices[list.indices[k]];
                    minX = std::min(minX, v.posX / v.clipW);
                    minY = std::min(minY, v.posY / v.clipW);
                    maxX = std::max(maxX, v.posX / v.clipW);
                    maxY = std::max(maxY, v.posY / v.clipW);
                }
            }
            // Vertex order in emitQuad: TL, TR, BR, BL.
            const Vertex& tl = list.vertices[list.indices[i0]];
            const Vertex& tr = list.vertices[list.indices[i0 + 1]];
            const Vertex& br = list.vertices[list.indices[i0 + 2]];
            (void)br;
            const Vertex& bl = list.vertices[list.indices[i0 + 5 <= i2 + 2 ? i0 + 3 : i0]];
            (void)bl;
            int x0 = std::max(0, int(std::floor(minX))), x1 = std::min(width - 1, int(std::ceil(maxX)) - 1);
            int y0 = std::max(0, int(std::floor(minY))), y1 = std::min(height - 1, int(std::ceil(maxY)) - 1);
            if (batch.clip.w > 0 && batch.clip.h > 0 && batch.clip.w < 1e8F) {
                x0 = std::max(x0, int(batch.clip.x));
                y0 = std::max(y0, int(batch.clip.y));
                x1 = std::min(x1, int(batch.clip.x + batch.clip.w) - 1);
                y1 = std::min(y1, int(batch.clip.y + batch.clip.h) - 1);
            }
            float quadW = std::max(0.001F, maxX - minX);
            float quadH = std::max(0.001F, maxY - minY);
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    float fx = (float(x) + 0.5F - minX) / quadW;
                    float fy = (float(y) + 0.5F - minY) / quadH;
                    float u = tl.u + (tr.u - tl.u) * fx;
                    float vTop = tl.v, vBottom = bl.v;
                    float vv = vTop + (vBottom - vTop) * fy;
                    Color tint{uint8_t(clampf(float(tl.color.r) + (float(tr.color.r) - float(tl.color.r)) * fx, 0, 255)),
                               uint8_t(clampf(float(tl.color.g) + (float(tr.color.g) - float(tl.color.g)) * fx, 0, 255)),
                               uint8_t(clampf(float(tl.color.b) + (float(tr.color.b) - float(tl.color.b)) * fx, 0, 255)),
                               uint8_t(clampf(float(tl.color.a) + (float(tr.color.a) - float(tl.color.a)) * fx, 0, 255))};
                    Color tex = samplePage(page, &glyphs, batch.texturePage, u, vv);
                    uint32_t style = tl.styleFlags;
                    if ((style & kStyleAlphaTest) != 0 && tl.alphaCutoff >= 0.0F &&
                        float(tex.a) / 255.0F < tl.alphaCutoff)
                        continue;
                    Color src{tint.r, tint.g, tint.b, uint8_t(float(tex.a) * float(tint.a) / 255.0F)};
                    if ((style & kStyleGrayscale) != 0) {
                        float lum = (0.2126F * src.r + 0.7152F * src.g + 0.0722F * src.b);
                        src.r = src.g = src.b = uint8_t(lum);
                    }
                    size_t at = (size_t(y) * size_t(width) + size_t(x)) * 4;
                    Color dst{fb.rgba[at], fb.rgba[at + 1], fb.rgba[at + 2], fb.rgba[at + 3]};
                    Color blended;
                    if (batch.blend == BlendMode::Additive) {
                        float sa = float(src.a) / 255.0F;
                        blended = {uint8_t(clampf(float(dst.r) + float(src.r) * sa, 0, 255)),
                                   uint8_t(clampf(float(dst.g) + float(src.g) * sa, 0, 255)),
                                   uint8_t(clampf(float(dst.b) + float(src.b) * sa, 0, 255)),
                                   uint8_t(clampf(float(dst.a) + float(src.a), 0, 255))};
                    } else if (batch.blend == BlendMode::Multiply) {
                        blended = dst;
                        float sa = float(src.a) / 255.0F;
                        blended.r = uint8_t(float(dst.r) * (1.0F - sa) + float(dst.r) * float(src.r) / 255.0F * sa);
                        blended.g = uint8_t(float(dst.g) * (1.0F - sa) + float(dst.g) * float(src.g) / 255.0F * sa);
                        blended.b = uint8_t(float(dst.b) * (1.0F - sa) + float(dst.b) * float(src.b) / 255.0F * sa);
                    } else {
                        blended = blendOver(dst, src);
                    }
                    fb.rgba[at] = blended.r;
                    fb.rgba[at + 1] = blended.g;
                    fb.rgba[at + 2] = blended.b;
                    fb.rgba[at + 3] = blended.a;
                }
            }
        }
    }
    return fb;
}

std::vector<uint8_t> encodePng(const Image& image) {
    std::vector<uint8_t> out = {137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<uint8_t> ihdr;
    appendU32Be(ihdr, uint32_t(image.width));
    appendU32Be(ihdr, uint32_t(image.height));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0}); // 8-bit RGBA, no interlace
    appendChunk(out, "IHDR", ihdr);

    std::vector<uint8_t> raw;
    raw.reserve(size_t(image.height) * (1 + size_t(image.width) * 4));
    for (int y = 0; y < image.height; ++y) {
        raw.push_back(0); // filter: none
        const uint8_t* row = &image.rgba[size_t(y) * size_t(image.width) * 4];
        raw.insert(raw.end(), row, row + size_t(image.width) * 4);
    }
    std::vector<uint8_t> idat = {0x78, 0x01};
    size_t offset = 0;
    while (offset < raw.size() || (raw.empty() && offset == 0)) {
        size_t chunk = std::min<size_t>(65535, raw.size() - offset);
        bool final = offset + chunk >= raw.size();
        idat.push_back(final ? 1 : 0);
        idat.push_back(uint8_t(chunk));
        idat.push_back(uint8_t(chunk >> 8));
        uint16_t nlen = uint16_t(~uint16_t(chunk));
        idat.push_back(uint8_t(nlen));
        idat.push_back(uint8_t(nlen >> 8));
        idat.insert(idat.end(), raw.begin() + offset, raw.begin() + offset + chunk);
        offset += chunk;
        if (final) break;
    }
    appendU32Be(idat, adler32(raw.data(), raw.size()));
    appendChunk(out, "IDAT", idat);
    appendChunk(out, "IEND", {});
    return out;
}

bool writePng(const std::filesystem::path& path, const Image& image) {
    auto bytes = encodePng(image);
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::FILE* f = std::fopen(path.string().c_str(), "wb");
    if (f == nullptr) return false;
    size_t written = std::fwrite(bytes.data(), 1, bytes.size(), f);
    bool ok = std::fclose(f) == 0 && written == bytes.size();
    return ok;
}

std::optional<MenuAction> hitTest(const std::vector<HitRect>& hits, Vec2 point) {
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (it->enabled && it->bounds.contains(point)) return it->action;
    }
    return std::nullopt;
}

} // namespace obsidian::ui
