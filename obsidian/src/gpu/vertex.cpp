#include "obsidian/gpu/vertex.hpp"

#include <cstring>

namespace obsidian::gpu {
namespace {

void store_matrix(float (&destination)[16], const math::Mat4& matrix) noexcept {
    std::memcpy(destination, matrix.m, sizeof(float) * 16u);
}

}  // namespace

void FrameUniforms::set_view(const math::Mat4& matrix) noexcept { store_matrix(view, matrix); }

void FrameUniforms::set_projection(const math::Mat4& matrix) noexcept {
    store_matrix(projection, matrix);
}

void FrameUniforms::set_view_projection(const math::Mat4& matrix) noexcept {
    store_matrix(view_projection, matrix);
}

void FrameUniforms::set_shadow_view_projection(const math::Mat4& matrix) noexcept {
    store_matrix(shadow_view_projection, matrix);
}

}  // namespace obsidian::gpu
