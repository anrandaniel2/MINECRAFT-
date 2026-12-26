# Third-party notices

OBSIDIAN vendors the following headers for a self-contained native build. Their license texts are retained beside the sources.

- **Vulkan Headers 1.4.370.0**, Khronos Group. See `third_party/vulkan/licenses/LICENSE.txt`, `Apache-2.0.txt`, and `MIT.txt`. Source: https://github.com/KhronosGroup/Vulkan-Headers/tree/vulkan-sdk-1.4.370.0
- **nlohmann/json 3.11.3**, Niels Lohmann. MIT license in `third_party/licenses/nlohmann-json-MIT.txt`. Source: https://github.com/nlohmann/json/tree/v3.11.3
- **stb_image**, Sean Barrett. Public-domain/MIT alternative license in `third_party/licenses/stb-LICENSE.txt`. Source: https://github.com/nothings/stb

The Vulkan loader, ICDs, glslang, and platform window systems are runtime/build tools, not linked into the native core by this project. Their respective licenses apply when those external tools are used. No game assets, account tokens, server traces, or reference-renderer binaries are included in `obsidian/`.
