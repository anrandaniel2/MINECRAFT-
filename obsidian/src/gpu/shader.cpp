#include "obsidian/gpu/shader.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace obsidian::gpu {
namespace {

// SPIR-V magic as stored in the first word of a module, little-endian.
constexpr std::uint32_t kSpirvMagic = 0x07230203u;
// Highest SPIR-V version this client accepts. Vulkan 1.1 devices accept 1.3 modules only when
// the driver advertises it, so the build pins 1.0/1.3 targets and the loader refuses newer.
constexpr std::uint32_t kMaxSpirvVersion = 0x00010600u;

}  // namespace

std::uint64_t hash_spirv(base::ByteSpan spirv) noexcept {
    // FNV-1a 64: tiny, stable, and good enough to key a pipeline cache.
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (base::Byte byte : spirv) {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= 0x100000001b3ull;
    }
    return hash;
}

base::Result<SpirvModule> parse_spirv(std::string_view name, base::ByteSpan spirv) {
    if (spirv.size() < 20 || spirv.size() % 4 != 0) {
        return base::Error{base::ErrorCode::ProtocolViolation,
                           std::string{name} + ": SPIR-V length is not a whole number of words"};
    }
    SpirvModule module;
    module.name = std::string{name};
    module.words.resize(spirv.size() / 4);
    std::memcpy(module.words.data(), spirv.data(), spirv.size());

    if (module.words[0] != kSpirvMagic) {
        return base::Error{base::ErrorCode::ProtocolViolation,
                           module.name + ": bad SPIR-V magic"};
    }
    const std::uint32_t version = module.words[1];
    if (version == 0 || version > kMaxSpirvVersion) {
        return base::Error{base::ErrorCode::Unsupported,
                           module.name + ": unsupported SPIR-V version"};
    }
    module.version = version;
    // Header word 3 is the module's result-id bound: it must be non-zero, otherwise the driver
    // rejects the module with a validation error raised far from the cause. (Word 2 is the
    // generator magic, not a word count.)
    if (module.words.size() < 5 || module.words[3] == 0) {
        return base::Error{base::ErrorCode::ProtocolViolation,
                           module.name + ": SPIR-V header has no id bound"};
    }
    module.id = hash_spirv(spirv);
    return module;
}

base::Status ShaderLibrary::load(std::string name, base::ByteSpan spirv) {
    auto parsed = parse_spirv(name, spirv);
    if (!parsed.ok()) {
        return parsed.error();
    }
    for (SpirvModule& existing : modules_) {
        if (existing.name == parsed.value().name) {
            existing = std::move(parsed.value());
            return {};
        }
    }
    modules_.push_back(std::move(parsed.value()));
    return {};
}

base::Status ShaderLibrary::load_from_directory(const std::string& directory) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path root{directory};
    if (!fs::is_directory(root, error)) {
        return base::Error{base::ErrorCode::NotFound, "shader directory not found: " + directory};
    }
    std::vector<fs::path> files;
    for (const fs::directory_entry& entry : fs::directory_iterator(root, error)) {
        if (!entry.is_regular_file(error)) {
            continue;
        }
        if (entry.path().extension() != ".spv") {
            continue;
        }
        files.push_back(entry.path());
    }
    if (error) {
        return base::Error{base::ErrorCode::IoFailure, "cannot enumerate " + directory};
    }
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        std::ifstream stream{file, std::ios::binary};
        if (!stream) {
            return base::Error{base::ErrorCode::IoFailure, "cannot open " + file.string()};
        }
        std::vector<char> bytes{std::istreambuf_iterator<char>{stream},
                                std::istreambuf_iterator<char>{}};
        // Modules are keyed by their stage name ("terrain.vert"); the .spv extension is a file
        // detail, and the embedded library uses the same keys as kTerrainVertex and friends.
        const std::string name = file.stem().string();
        if (auto status = load(name, base::ByteSpan{
                                          reinterpret_cast<const base::Byte*>(bytes.data()),
                                          bytes.size()});
            !status.ok()) {
            return status;
        }
    }
    return {};
}

const SpirvModule* ShaderLibrary::find(std::string_view name) const noexcept {
    for (const SpirvModule& module : modules_) {
        if (module.name == name) {
            return &module;
        }
    }
    return nullptr;
}

}  // namespace obsidian::gpu
