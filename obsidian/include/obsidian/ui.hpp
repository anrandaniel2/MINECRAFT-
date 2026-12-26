// Retained UI model and painters.
//
// The draw-list vertex layout carries the same fields as the reference
// client's UiVertex (logical XY pre-multiplied by clip W, homogeneous clip
// Z/W, UV, RGBA8 colour, linear lighting/coverage, overlay colour, style
// flags, alpha cutoff) so the production data contract is preserved while
// the GPU backend is the Obsidian Vulkan renderer.
//
// OreUI home and the JSON-UI subset painter both emit into this draw list;
// the software rasterizer below consumes the identical list, which is what
// the screenshot regression tests compare against.
#pragma once

#include "obsidian/core.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace obsidian::ui {

// Style bits (values mirror the reference render-api flags).
inline constexpr uint32_t kStyleGlint = 1u << 1;
inline constexpr uint32_t kStyleGrayscale = 1u << 2;
inline constexpr uint32_t kStyleBilinear = 91u; // renderer-defined slot kept stable
inline constexpr uint32_t kStyleAlphaTest = 1u << 4;
inline constexpr uint32_t kStyleFontSdf = 1u << 5;
inline constexpr uint32_t kStyleShadow = 1u << 6;
inline constexpr uint32_t kStyleRepeatX = 1u << 7;
inline constexpr uint32_t kStyleRepeatY = 1u << 8;

struct Vertex {
    float posX = 0, posY = 0;   // logical XY * clipW
    float clipZ = 0, clipW = 1; // homogeneous clip
    float u = 0, v = 0;
    Color color{};
    float modelLight = 1.0F;
    float overlay[4] = {0, 0, 0, 0};
    uint32_t styleFlags = 0;
    float alphaCutoff = -1.0F;
    [[nodiscard]] bool alphaTest() const { return (styleFlags & kStyleAlphaTest) != 0; }
};
static_assert(sizeof(Vertex) == 56, "UI vertex layout is a contract with the GPU path");

enum class BlendMode : uint8_t { Normal, Additive, Multiply };

struct Batch {
    uint16_t texturePage = 0;
    Rect2f clip{};
    BlendMode blend = BlendMode::Normal;
    bool depthTest = false;
    bool depthWrite = false;
    bool worldProjection = false;
    uint32_t indexRangeBegin = 0;
    uint32_t indexRangeCount = 0;
};

struct DrawList {
    uint64_t revision = 0;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Batch> batches;
    void clear() { vertices.clear(); indices.clear(); batches.clear(); }
    [[nodiscard]] bool empty() const { return batches.empty(); }
};

// Incremental builder that merges consecutive quads sharing batch state.
class DrawBuilder {
public:
    explicit DrawBuilder(DrawList& list, uint64_t revision = 0) : list_(list) { list_.revision = revision; }

    // Solid quad (texture page 0 is the white page for these).
    void quad(Rect2f rect, Color color, float opacity = 1.0F);
    // Textured quad.
    void textured(Rect2f rect, Rect2f uvRect, uint16_t page, Color tint, uint32_t styleFlags = kStyleBilinear);
    // One-texel outline.
    void border(Rect2f rect, Color color);
    // Glyph-atlas text. sizePx is the em height in logical pixels.
    void text(std::string_view text, Vec2 origin, float sizePx, Color color, bool shadow = false);
    void textCentered(std::string_view text, Rect2f bounds, float sizePx, Color color, bool shadow = false);

    void setClip(Rect2f clip) { clip_ = clip; }
    [[nodiscard]] Rect2f clip() const { return clip_; }

private:
    void beginBatch(uint16_t page, BlendMode blend);
    void emitQuad(const Vertex* v4, const Rect2f& uvRect, uint16_t page, uint32_t styleFlags);
    DrawList& list_;
    Rect2f clip_{0, 0, 1e9F, 1e9F};
    bool batchOpen_ = false;
};

// ---- Font -------------------------------------------------------------------
// Stroke-derived glyph atlas: each glyph is rasterised once into a shared
// page as a smooth coverage field. The Vulkan UI shader samples it with
// derivatives-aware filtering, matching the reference SDF text path.

inline constexpr int kGlyphCellW = 64;
inline constexpr int kGlyphCellH = 80;
inline constexpr int kGlyphColumns = 16;
inline constexpr int kGlyphRows = 12; // 95 printable glyphs fit with room for extras

struct GlyphPage {
    int width = kGlyphColumns * kGlyphCellW;  // 1024
    int height = kGlyphRows * kGlyphCellH;    // 960
    std::vector<uint8_t> coverage;            // single channel
    [[nodiscard]] Rect2f uvFor(char c) const;
};

[[nodiscard]] GlyphPage buildGlyphPage();
[[nodiscard]] float textWidth(std::string_view text, float sizePx);
[[nodiscard]] float textHeight(float sizePx);

// ---- OreUI theme (values from crates/ui/src/oreui_theme) --------------------
namespace theme {
inline constexpr Color kText = Color::rgb(0xffffff);
inline constexpr Color kTextDimmer = Color::rgb(0xd0d1d4);
inline constexpr Color kTextDimmest = Color::rgb(0xb1b2b5);
inline constexpr Color kTextDark = Color::rgb(0x1e1e1f);
inline constexpr Color kBorder = Color::rgb(0x1e1e1f);
inline constexpr Color kTextShadow = Color::rgba(0x000000, 77);
inline constexpr float kGuiPixelsPerRem = 5.0F;
inline constexpr float kButtonHeightRem = 4.0F;
inline constexpr float kHeaderHeightRem = 4.8F;

struct Role {
    Color fill, hovered, pressed, text, shadow, border;
    Color specularA, specularB;
};
inline constexpr Role kPrimary{Color::rgb(0x3c8527), Color::rgb(0x2a641c), Color::rgb(0x1d4d13),
                               kText, Color::rgb(0x1d4d13), kBorder, Color::rgba(0xffffff, 51), Color::rgba(0xffffff, 26)};
inline constexpr Role kSecondary{Color::rgb(0xd0d1d4), Color::rgb(0xb1b2b5), Color::rgb(0xafb0b3),
                                 kTextDark, Color::rgb(0x58585a), kBorder, Color::rgba(0xffffff, 153), Color::rgba(0xffffff, 102)};
inline constexpr Role kNeutral{Color::rgb(0x48494a), Color::rgb(0x58585a), Color::rgb(0x313233),
                               kText, Color::rgb(0x313233), kBorder, Color::rgba(0xffffff, 51), Color::rgba(0xffffff, 26)};
inline constexpr Role kNeutral80{Color::rgb(0x313233), Color::rgb(0x48494a), Color::rgb(0x242425),
                                 kText, Color::rgb(0x242425), kBorder, Color::rgba(0xffffff, 26), Color::rgba(0x000000, 102)};
inline constexpr Role kDisabled{Color::rgb(0xb1b2b5), Color::rgb(0xb1b2b5), Color::rgb(0xb1b2b5),
                                Color::rgb(0x58585a), Color::rgb(0x8c8d90), kBorder, Color{0, 0, 0, 0}, Color{0, 0, 0, 0}};
} // namespace theme

// ---- OreUI home screen ------------------------------------------------------

enum class MenuAction : uint8_t {
    None, Play, CreateWorld, Worlds, Settings, Marketplace, SignIn, SignOut, Quit, Back,
};

struct HitRect {
    MenuAction action = MenuAction::None;
    Rect2f bounds{};
    bool enabled = true;
};

struct HomeView {
    std::string playerName;
    bool signedIn = false;
    bool updateAvailable = false;
};

struct HomeState {
    int hovered = -1;  // index into actions list, -1 = none
    int focused = 0;
};

// Paints the OreUI home screen (the client-owned main menu) into `list` for
// a viewport of `size` logical pixels. `remPx` is logical pixels per rem
// (GUI scale already applied by the caller). Returns hit rectangles in
// painting order.
[[nodiscard]] std::vector<HitRect> paintHome(DrawList& list, Vec2 size, float remPx,
                                             const HomeView& view, const HomeState& state,
                                             uint64_t revision = 1);

// Raised OreUI button (fill, bottom shadow strip, top-left speculars, border).
void paintRaisedButton(DrawBuilder& builder, Rect2f bounds, const theme::Role& role, bool pressed);
void paintPanel(DrawBuilder& builder, Rect2f bounds, Color fill);

// ---- JSON-UI (subset) -------------------------------------------------------
// Supported control types with the reference engine's semantics covered by
// the snapshot fixtures: panel, stack_panel, stack_grid, grid, image, label,
// button, edit_box (visual), progress_bar visuals via image+nineslice skip.
// Sizes accept numbers (rem), "N%", "Nrem", "Npx"; anchors/offsets basic.

struct JsonVars {
    std::unordered_map<std::string, std::string> strings;
    std::unordered_map<std::string, double> numbers;
};

struct JsonUiResult {
    DrawList list;
    std::vector<HitRect> hits;
    bool ok = false;
    std::string error;
};

[[nodiscard]] JsonUiResult paintJsonUi(std::string_view jsonText, Vec2 size, float remPx,
                                       const JsonVars& vars, uint64_t revision = 1);

// ---- Software rasterizer + PNG ----------------------------------------------

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba; // RGBA8 row-major
    [[nodiscard]] Color pixel(int x, int y) const {
        size_t i = (size_t(y) * size_t(width) + size_t(x)) * 4;
        return {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
    }
};

// Rasterises a draw list. pages[0] is the glyph coverage page, pages[1] the
// white page; additional pages are texture-page images when provided.
[[nodiscard]] Image rasterize(const DrawList& list, int width, int height,
                              const std::vector<Image>& pages, Color clear = {0, 0, 0, 255});

// Stored-block PNG encoder (no compression dependency).
bool writePng(const std::filesystem::path& path, const Image& image);
[[nodiscard]] std::vector<uint8_t> encodePng(const Image& image);

[[nodiscard]] std::optional<MenuAction> hitTest(const std::vector<HitRect>& hits, Vec2 point);

} // namespace obsidian::ui
