# Project OBSIDIAN — native C++ Bedrock client.
#
# Build (desktop):
#   cmake -S obsidian -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
# Vulkan headers are found via the standard VulkanHeaders CMake config
# package (SDK / vcpkg / distro package). The renderer loads the Vulkan
# loader at runtime (libvulkan.so.1), so no loader link dependency exists.
cmake_minimum_required(VERSION 3.16)
project(obsidian LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(CTest)
find_package(Threads REQUIRED)

option(OBSIDIAN_BUILD_VULKAN "Build the Vulkan renderer" ON)
option(OBSIDIAN_BUILD_CLIENT "Build the obsidian executable" ON)

# ---------------------------------------------------------------------------
# Core library: platform-independent game/world/protocol/UI code.
# ---------------------------------------------------------------------------
add_library(obsidian_core STATIC
    src/assets.cpp
    src/audio.cpp
    src/bridge.cpp
    src/core.cpp
    src/game.cpp
    src/json.cpp
    src/meshing.cpp
    src/sim.cpp
    src/ui.cpp
    src/wire.cpp
    src/world.cpp
)
target_include_directories(obsidian_core PUBLIC include)
target_link_libraries(obsidian_core PUBLIC Threads::Threads)
if(UNIX AND NOT APPLE)
    target_link_libraries(obsidian_core PUBLIC ${CMAKE_DL_LIBS})
endif()
target_compile_options(obsidian_core PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wno-unused-parameter>)

# ---------------------------------------------------------------------------
# Platform: X11 via runtime dlopen (no build-time headers) + headless.
# ---------------------------------------------------------------------------
add_library(obsidian_platform STATIC src/platform.cpp)
target_link_libraries(obsidian_platform PUBLIC obsidian_core)

# ---------------------------------------------------------------------------
# Renderer abstraction + NullRenderer.
# ---------------------------------------------------------------------------
add_library(obsidian_render STATIC src/render.cpp)
target_link_libraries(obsidian_render PUBLIC obsidian_core)

# ---------------------------------------------------------------------------
# Vulkan renderer: runtime-loaded loader, SPIR-V embedded from
# shaders/generated/*.spv.h (regenerate with tools/compile_shaders.js).
# ---------------------------------------------------------------------------
if(OBSIDIAN_BUILD_VULKAN)
    find_package(VulkanHeaders QUIET CONFIG)
    if(NOT VulkanHeaders_FOUND)
        # Local developer installs (not required for packaged builds).
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../.local/thirdparty/Vulkan-Headers/install")
        if(DEFINED ENV{HOME})
            list(APPEND CMAKE_PREFIX_PATH "$ENV{HOME}/.local/thirdparty/Vulkan-Headers/install")
        endif()
        find_package(VulkanHeaders QUIET CONFIG)
    endif()
    if(NOT VulkanHeaders_FOUND)
        message(FATAL_ERROR
            "VulkanHeaders CMake package not found. Install Vulkan-Headers "
            "(https://github.com/KhronosGroup/Vulkan-Headers) or pass "
            "-DCMAKE_PREFIX_PATH=<prefix>. Use -DOBSIDIAN_BUILD_VULKAN=OFF "
            "to build without the Vulkan renderer.")
    endif()

    add_library(obsidian_vulkan STATIC src/vulkan_renderer.cpp)
    target_link_libraries(obsidian_vulkan PUBLIC obsidian_render Vulkan::Headers)
    target_compile_options(obsidian_vulkan PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wno-unused-parameter>)
endif()

# ---------------------------------------------------------------------------
# Client executable.
# ---------------------------------------------------------------------------
if(OBSIDIAN_BUILD_CLIENT)
    add_executable(obsidian src/main.cpp)
    target_link_libraries(obsidian PRIVATE obsidian_core obsidian_platform obsidian_render)
    if(OBSIDIAN_BUILD_VULKAN)
        target_link_libraries(obsidian PRIVATE obsidian_vulkan)
        target_compile_definitions(obsidian PRIVATE OBSIDIAN_HAS_VULKAN=1)
    endif()
endif()

# ---------------------------------------------------------------------------
# Tests.
# ---------------------------------------------------------------------------
if(BUILD_TESTING)
    add_executable(obsidian_tests tests/smoke_tests.cpp)
    target_link_libraries(obsidian_tests PRIVATE obsidian_core obsidian_platform obsidian_render)
    if(OBSIDIAN_BUILD_VULKAN)
        target_link_libraries(obsidian_tests PRIVATE obsidian_vulkan)
        target_compile_definitions(obsidian_tests PRIVATE OBSIDIAN_HAS_VULKAN=1)
    endif()
    add_test(NAME obsidian_smoke COMMAND obsidian_tests)
endif()
