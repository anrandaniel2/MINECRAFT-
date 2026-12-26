// SPIR-V module validation and the shader library the pipeline cache consumes.
//
// Shaders are authored in GLSL under `shaders/` and compiled to SPIR-V by the build (glslc from
// the Android NDK or the Vulkan SDK). The checked-in `.spv` files let the client build and run
// where no shader compiler is installed, and let tests assert the shipped binaries are the ones
// the pipeline cache expects.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/bytes.hpp"
#include "obsidian/base/result.hpp"
#include "obsidian/gpu/types.hpp"

namespace obsidian::gpu {

// A validated SPIR-V module. `id` is stable across processes (FNV-1a of the bytecode) so a
// pipeline cache can be keyed by it without shipping a full hash.
struct SpirvModule {
    std::string name;
    std::uint64_t id = 0;
    std::uint32_t version = 0;
    std::vector<std::uint32_t> words;

    [[nodiscard]] base::ByteSpan bytes() const noexcept {
        return base::ByteSpan{reinterpret_cast<const base::Byte*>(words.data()),
                              words.size() * sizeof(std::uint32_t)};
    }
};

// Owns every module the client can instantiate. Loading validates the SPIR-V magic, version and
// word count; a module that fails validation is rejected with a message naming the file, so a
// broken build fails at startup instead of producing driver errors on a user's phone.
class ShaderLibrary {
public:
    [[nodiscard]] base::Status load(std::string name, base::ByteSpan spirv);
    [[nodiscard]] base::Status load_from_directory(const std::string& directory);
    [[nodiscard]] const SpirvModule* find(std::string_view name) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return modules_.size(); }

    // The canonical module names the renderer requests. Declared here so a missing shader is a
    // compile-time-visible list rather than a string literal in a renderer.
    static constexpr std::string_view kTerrainVertex = "terrain.vert";
    static constexpr std::string_view kTerrainFragment = "terrain.frag";
    static constexpr std::string_view kEntityVertex = "entity.vert";
    static constexpr std::string_view kEntityFragment = "entity.frag";
    static constexpr std::string_view kUiVertex = "ui.vert";
    static constexpr std::string_view kUiFragment = "ui.frag";
    static constexpr std::string_view kParticleVertex = "particle.vert";
    static constexpr std::string_view kParticleFragment = "particle.frag";
    static constexpr std::string_view kSkyVertex = "sky.vert";
    static constexpr std::string_view kSkyFragment = "sky.frag";
    static constexpr std::string_view kShadowVertex = "shadow.vert";
    static constexpr std::string_view kShadowFragment = "shadow.frag";

private:
    std::vector<SpirvModule> modules_;
};

// Parses and validates a SPIR-V blob. Exposed for tests and the shader check tool.
[[nodiscard]] base::Result<SpirvModule> parse_spirv(std::string_view name,
                                                    base::ByteSpan spirv);

// FNV-1a over the bytecode; stable across builds and platforms.
[[nodiscard]] std::uint64_t hash_spirv(base::ByteSpan spirv) noexcept;

}  // namespace obsidian::gpu
