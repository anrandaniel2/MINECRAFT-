#include "obsidian/core/ui.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::core {
namespace {

bool finite(float value) { return std::isfinite(value); }

bool finite_vertex(const UiRenderVertex& vertex) {
  return finite(vertex.position.x) && finite(vertex.position.y) && finite(vertex.clip_z) &&
         finite(vertex.clip_w) && finite(vertex.uv.x) && finite(vertex.uv.y) &&
         finite(vertex.alpha_cutoff) && finite(vertex.model_light) &&
         std::all_of(vertex.overlay_color.begin(), vertex.overlay_color.end(), finite) &&
         vertex.alpha_cutoff <= 1.0f && vertex.model_light >= 0.0f;
}

std::vector<std::uint32_t> utf8_codepoints(const std::string& text) {
  std::vector<std::uint32_t> result;
  for (std::size_t i = 0; i < text.size();) {
    const auto first = static_cast<std::uint8_t>(text[i]);
    std::uint32_t codepoint = 0;
    std::size_t count = 0;
    if (first < 0x80) { codepoint = first; count = 1; }
    else if ((first & 0xe0) == 0xc0) { codepoint = first & 0x1f; count = 2; }
    else if ((first & 0xf0) == 0xe0) { codepoint = first & 0x0f; count = 3; }
    else if ((first & 0xf8) == 0xf0) { codepoint = first & 0x07; count = 4; }
    else { result.push_back(0xfffd); ++i; continue; }
    if (i + count > text.size()) { result.push_back(0xfffd); break; }
    for (std::size_t j = 1; j < count; ++j) {
      const auto next = static_cast<std::uint8_t>(text[i + j]);
      if ((next & 0xc0) != 0x80) { codepoint = 0xfffd; count = 1; break; }
      codepoint = (codepoint << 6) | (next & 0x3f);
    }
    result.push_back(codepoint);
    i += count;
  }
  return result;
}

}  // namespace

std::size_t UiRenderInput::draw_bytes() const {
  const std::size_t vertex_bytes = vertices.size() * sizeof(UiRenderVertex);
  const std::size_t index_bytes = indices.size() * sizeof(std::uint32_t);
  const std::size_t batch_bytes = batches.size() * sizeof(UiRenderBatch);
  if (vertex_bytes > std::numeric_limits<std::size_t>::max() - index_bytes) return std::numeric_limits<std::size_t>::max();
  const std::size_t geometry = vertex_bytes + index_bytes;
  if (geometry > std::numeric_limits<std::size_t>::max() - batch_bytes) return std::numeric_limits<std::size_t>::max();
  return geometry + batch_bytes;
}

UiRenderError UiRenderInput::validate() const {
  if (vertices.size() > kMaxUiVertices) return UiRenderError::vertex_limit;
  if (indices.size() > kMaxUiIndices) return UiRenderError::index_limit;
  if (batches.size() > kMaxUiBatches) return UiRenderError::batch_limit;
  if (viewport_size[0] == 0 || viewport_size[1] == 0) return UiRenderError::invalid_viewport;
  const auto [left, top, right, bottom] = safe_area;
  if (static_cast<std::uint64_t>(left) + right > viewport_size[0] ||
      static_cast<std::uint64_t>(top) + bottom > viewport_size[1]) return UiRenderError::invalid_safe_area;
  for (const auto& vertex : vertices) if (!finite_vertex(vertex)) return UiRenderError::non_finite_vertex;
  if (!indices.empty()) {
    const auto maximum = *std::max_element(indices.begin(), indices.end());
    if (maximum >= vertices.size()) return UiRenderError::vertex_index_out_of_bounds;
  }
  if (draw_bytes() > kMaxUiDrawBytes) return UiRenderError::draw_byte_limit;
  std::size_t expected_first = 0;
  std::optional<std::uint32_t> previous_scope;
  std::vector<std::uint32_t> completed_scopes;
  for (std::size_t i = 0; i < batches.size(); ++i) {
    const auto& batch = batches[i];
    if (batch.isolated_depth_scope != previous_scope) {
      if (previous_scope) completed_scopes.push_back(*previous_scope);
      if (batch.isolated_depth_scope &&
          std::find(completed_scopes.begin(), completed_scopes.end(), *batch.isolated_depth_scope) != completed_scopes.end())
        return UiRenderError::invalid_depth_scope;
      previous_scope = batch.isolated_depth_scope;
    }
    if (batch.index_count == 0) return UiRenderError::empty_batch;
    if (batch.first_index != expected_first) return UiRenderError::batch_order;
    const std::uint64_t end = static_cast<std::uint64_t>(batch.first_index) + batch.index_count;
    if (end > indices.size()) return UiRenderError::batch_range;
    expected_first = static_cast<std::size_t>(end);
    if (batch.texture_page >= texture_pages) return UiRenderError::texture_page;
    const bool composite_only = batch.blend_mode == kUiBlendBackdrop ||
                                batch.blend_mode == kUiBlendFilter;
    const bool screen_only = composite_only || batch.filter_group.has_value();
    if (batch.blend_mode > kUiBlendFilter ||
        (batch.filter_group && batch.blend_mode != kUiBlendAlpha) ||
        (screen_only && batch.world_projection != 0) ||
        (composite_only && (batch.depth_test != 0 || batch.depth_write != 0)))
      return UiRenderError::unsupported_blend;
    if (batch.depth_test > 1 || batch.depth_write > 1) return UiRenderError::unsupported_depth;
    if (batch.world_projection > 1 ||
        (batch.isolated_depth_scope && batch.world_projection != 0) ||
        ((batch.depth_test == 1 || batch.depth_write == 1) && batch.world_projection == 0 && !batch.isolated_depth_scope))
      return UiRenderError::unsupported_projection;
    const auto& s = batch.scissor;
    if (s.width == 0 || s.height == 0 || static_cast<std::uint64_t>(s.x) + s.width > viewport_size[0] ||
        static_cast<std::uint64_t>(s.y) + s.height > viewport_size[1]) return UiRenderError::invalid_scissor;
  }
  return expected_first == indices.size() ? UiRenderError::none : UiRenderError::batch_range;
}

UiScissor intersect_scissor(UiScissor a, UiScissor b) {
  const std::uint64_t left = std::max(a.x, b.x);
  const std::uint64_t top = std::max(a.y, b.y);
  const std::uint64_t right = std::min<std::uint64_t>(static_cast<std::uint64_t>(a.x) + a.width,
                                                       static_cast<std::uint64_t>(b.x) + b.width);
  const std::uint64_t bottom = std::min<std::uint64_t>(static_cast<std::uint64_t>(a.y) + a.height,
                                                        static_cast<std::uint64_t>(b.y) + b.height);
  if (right <= left || bottom <= top) return {0, 0, 0, 0};
  return {static_cast<std::uint32_t>(left), static_cast<std::uint32_t>(top),
          static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top)};
}

std::optional<UiScissor> safe_scissor(std::array<std::uint32_t, 2> viewport,
                                      std::array<std::uint32_t, 4> safe_area,
                                      std::optional<UiScissor> requested) {
  const auto [left, top, right, bottom] = safe_area;
  if (static_cast<std::uint64_t>(left) + right > viewport[0] ||
      static_cast<std::uint64_t>(top) + bottom > viewport[1]) return std::nullopt;
  UiScissor safe{left, top, viewport[0] - left - right, viewport[1] - top - bottom};
  if (safe.width == 0 || safe.height == 0) return std::nullopt;
  if (requested) safe = intersect_scissor(safe, *requested);
  if (safe.width == 0 || safe.height == 0) return std::nullopt;
  return safe;
}

UiSceneBuilder::UiSceneBuilder(std::array<std::uint32_t, 2> viewport,
                               std::array<std::uint32_t, 4> safe_area) {
  input_.viewport_size = viewport;
  input_.safe_area = safe_area;
}

void UiSceneBuilder::begin_batch(const BatchKey& key) {
  if (current_key_ && *current_key_ == key) return;
  UiRenderBatch batch;
  batch.texture_page = key.texture_page;
  batch.scissor = key.scissor;
  batch.first_index = static_cast<std::uint32_t>(input_.indices.size());
  batch.blend_mode = key.blend_mode;
  input_.batches.push_back(batch);
  current_key_ = key;
}

void UiSceneBuilder::quad(Vec2 top_left, Vec2 size, Vec2 uv_min, Vec2 uv_max,
                          std::array<std::uint8_t, 4> color, std::uint32_t texture_page,
                          std::uint32_t style_flags, std::uint32_t blend_mode,
                          std::optional<UiScissor> requested_scissor) {
  const auto scissor = safe_scissor(input_.viewport_size, input_.safe_area, requested_scissor);
  if (!scissor || size.x <= 0.0f || size.y <= 0.0f) return;
  begin_batch({texture_page, *scissor, blend_mode});
  const Vec2 positions[4] = {top_left, {top_left.x + size.x, top_left.y},
                             {top_left.x + size.x, top_left.y + size.y}, {top_left.x, top_left.y + size.y}};
  const Vec2 uvs[4] = {{uv_min.x, uv_min.y}, {uv_max.x, uv_min.y}, {uv_max.x, uv_max.y}, {uv_min.x, uv_max.y}};
  const std::uint32_t first = static_cast<std::uint32_t>(input_.vertices.size());
  for (int i = 0; i < 4; ++i) {
    UiRenderVertex vertex;
    vertex.position = positions[i];
    vertex.clip_z = 0.0f;
    vertex.clip_w = 1.0f;
    vertex.uv = uvs[i];
    vertex.color = color;
    vertex.style_flags = style_flags;
    input_.vertices.push_back(vertex);
  }
  input_.indices.insert(input_.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
  input_.batches.back().index_count += 6;
}

void UiSceneBuilder::text(Vec2 origin, const std::string& utf8, const std::vector<UiGlyph>& glyphs,
                          float scale, std::array<std::uint8_t, 4> color,
                          std::uint32_t texture_page, std::optional<UiScissor> scissor) {
  if (scale <= 0.0f || !finite(scale)) return;
  Vec2 pen = origin;
  for (const auto codepoint : utf8_codepoints(utf8)) {
    if (codepoint == '\n') { pen.x = origin.x; pen.y += 16.0f * scale; continue; }
    if (codepoint == '\t') { pen.x += 16.0f * scale; continue; }
    const UiGlyph* glyph = nullptr;
    if (codepoint < glyphs.size() && glyphs[codepoint].advance > 0.0f) glyph = &glyphs[codepoint];
    else if (codepoint != '?' && '?' < glyphs.size() && glyphs['?'].advance > 0.0f) glyph = &glyphs['?'];
    if (glyph == nullptr) continue;
    quad({pen.x + glyph->bearing.x * scale, pen.y + glyph->bearing.y * scale},
         {glyph->size.x * scale, glyph->size.y * scale}, glyph->uv_min, glyph->uv_max,
         color, texture_page, 0, kUiBlendAlpha, scissor);
    pen.x += glyph->advance * scale;
  }
}

UiRenderInput UiSceneBuilder::finish(std::uint64_t revision) const {
  auto result = input_;
  result.revision = revision;
  return result;
}

void UiSceneBuilder::clear() {
  input_.vertices.clear();
  input_.indices.clear();
  input_.batches.clear();
  current_key_.reset();
}

}  // namespace obsidian::core
