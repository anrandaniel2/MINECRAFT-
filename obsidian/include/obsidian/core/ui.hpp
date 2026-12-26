#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "obsidian/core/math.hpp"

namespace obsidian::core {

inline constexpr std::size_t kMaxUiVertices = 262144;
inline constexpr std::size_t kMaxUiIndices = 393216;
inline constexpr std::size_t kMaxUiBatches = 8192;
inline constexpr std::size_t kMaxUiDrawBytes = 16 * 1024 * 1024;
inline constexpr std::uint32_t kUiBlendAlpha = 0;
inline constexpr std::uint32_t kUiBlendInvert = 1;
inline constexpr std::uint32_t kUiBlendBackdrop = 2;
inline constexpr std::uint32_t kUiBlendFilter = 3;
inline constexpr std::uint32_t kUiStyleRadialGradient = 1;
inline constexpr std::uint32_t kUiStyleGlint = 1 << 1;
inline constexpr std::uint32_t kUiStyleColorMask = 1 << 7;
inline constexpr std::uint32_t kUiStyleBilinear = 1 << 3;
inline constexpr std::uint32_t kUiStyleAlphaTest = 1 << 4;
inline constexpr std::uint32_t kUiStyleAdditive = 1 << 9;
inline constexpr std::uint32_t kUiStyleParticle = 1 << 10;
inline constexpr std::uint32_t kUiStyleModelVertex = 1 << 17;

struct UiRenderVertex {
  Vec2 position{}; // physical screen pixels multiplied by clip_w.
  float clip_z = 0.0f;
  float clip_w = 1.0f;
  Vec2 uv{};
  std::array<std::uint8_t, 4> color{255, 255, 255, 255};
  std::uint32_t style_flags = 0;
  float alpha_cutoff = -1.0f;
  float model_light = 1.0f;
  std::array<float, 4> overlay_color{};
};
static_assert(sizeof(UiRenderVertex) == 56, "UI vertex contract changed");

struct UiScissor {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  constexpr UiScissor() = default;
  constexpr UiScissor(std::uint32_t x_value, std::uint32_t y_value,
                      std::uint32_t width_value, std::uint32_t height_value)
      : x(x_value), y(y_value), width(width_value), height(height_value) {}
  constexpr bool operator==(const UiScissor&) const = default;
};

struct UiRenderBatch {
  std::uint32_t texture_page = 0;
  UiScissor scissor{};
  std::uint32_t first_index = 0;
  std::uint32_t index_count = 0;
  std::uint32_t blend_mode = kUiBlendAlpha;
  std::uint32_t depth_test = 0;
  std::uint32_t depth_write = 0;
  std::uint32_t world_projection = 0;
  std::optional<std::uint32_t> isolated_depth_scope;
  std::optional<std::uint32_t> filter_group;
};

enum class UiRenderError : std::uint8_t {
  none,
  vertex_limit,
  index_limit,
  batch_limit,
  invalid_viewport,
  invalid_safe_area,
  non_finite_vertex,
  vertex_index_out_of_bounds,
  draw_byte_limit,
  empty_batch,
  batch_order,
  batch_range,
  texture_page,
  unsupported_blend,
  unsupported_depth,
  unsupported_projection,
  invalid_scissor,
  invalid_depth_scope,
};

struct UiRenderInput {
  std::uint64_t revision = 0;
  std::array<std::uint32_t, 2> viewport_size{1, 1};
  std::array<std::uint32_t, 4> safe_area{0, 0, 0, 0}; // left, top, right, bottom insets.
  std::vector<UiRenderVertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<UiRenderBatch> batches;
  std::uint32_t texture_pages = 1;

  UiRenderError validate() const;
  std::size_t draw_bytes() const;
};

struct UiGlyph {
  Vec2 uv_min{};
  Vec2 uv_max{1.0f, 1.0f};
  Vec2 size{};
  Vec2 bearing{};
  float advance = 0.0f;
};

class UiSceneBuilder {
 public:
  UiSceneBuilder(std::array<std::uint32_t, 2> viewport,
                 std::array<std::uint32_t, 4> safe_area = {0, 0, 0, 0});
  void quad(Vec2 top_left, Vec2 size, Vec2 uv_min, Vec2 uv_max,
            std::array<std::uint8_t, 4> color = {255, 255, 255, 255},
            std::uint32_t texture_page = 0, std::uint32_t style_flags = 0,
            std::uint32_t blend_mode = kUiBlendAlpha,
            std::optional<UiScissor> scissor = std::nullopt);
  void text(Vec2 origin, const std::string& utf8, const std::vector<UiGlyph>& glyphs,
            float scale = 1.0f, std::array<std::uint8_t, 4> color = {255, 255, 255, 255},
            std::uint32_t texture_page = 0, std::optional<UiScissor> scissor = std::nullopt);
  UiRenderInput finish(std::uint64_t revision = 0) const;
  const UiRenderInput& input() const { return input_; }
  void clear();

 private:
  struct BatchKey {
    std::uint32_t texture_page;
    UiScissor scissor;
    std::uint32_t blend_mode;
    bool operator==(const BatchKey&) const = default;
  };
  void begin_batch(const BatchKey& key);
  UiRenderInput input_;
  std::optional<BatchKey> current_key_;
};

UiScissor intersect_scissor(UiScissor a, UiScissor b);
std::optional<UiScissor> safe_scissor(std::array<std::uint32_t, 2> viewport,
                                      std::array<std::uint32_t, 4> safe_area,
                                      std::optional<UiScissor> requested = std::nullopt);

}  // namespace obsidian::core
