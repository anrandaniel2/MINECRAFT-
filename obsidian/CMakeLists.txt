# Obsidian: native C++ Minecraft Bedrock client with a custom mobile Vulkan renderer.
#
# No Rust is linked into this client. The Go networking core (`core/`) is preserved verbatim and
# talks to this client over the existing local socket bridge, see include/obsidian/net.
cmake_minimum_required(VERSION 3.20)

project(obsidian
    VERSION 0.1.0
    DESCRIPTION "Obsidian: native C++ Bedrock client with a mobile-first Vulkan renderer"
    LANGUAGES CXX)

option(OBSIDIAN_BUILD_TESTS "Build the unit and golden-image test suite" ON)
option(OBSIDIAN_BUILD_TOOLS "Build profiling and asset tooling" ON)
option(OBSIDIAN_VULKAN "Compile the Vulkan graphics backend" ON)
option(OBSIDIAN_WERROR "Treat compiler warnings as errors" ON)
option(OBSIDIAN_SANITIZE "Build the test suite with address and UB sanitizers" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

if(ANDROID)
    set(OBSIDIAN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(OBSIDIAN_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    # The swapchain creates its surface from the NativeActivity's ANativeWindow.
    add_compile_definitions(VK_USE_PLATFORM_ANDROID_KHR=1)
    # The Java package of the activities, so the JNI natives are registered on the right classes.
    # packaging/android/build-apk.sh passes the application id from runtime.json.
    set(OBSIDIAN_ANDROID_APP_ID "app.cinnabar.client" CACHE STRING
        "Android application id the JNI bridge registers its natives on")
    string(REPLACE "." "/" OBSIDIAN_ANDROID_JAVA_PREFIX "${OBSIDIAN_ANDROID_APP_ID}")
endif()

# ---------------------------------------------------------------------------------------------
# Warnings: one policy for every translation unit.
# ---------------------------------------------------------------------------------------------
add_library(obsidian_warnings INTERFACE)
if(MSVC)
    target_compile_options(obsidian_warnings INTERFACE /W4 /permissive- /EHsc)
    if(OBSIDIAN_WERROR)
        target_compile_options(obsidian_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(obsidian_warnings INTERFACE
        -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast
        -Wcast-align -Wunused -Woverloaded-virtual -Wconversion -Wsign-conversion
        -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough)
    if(OBSIDIAN_WERROR)
        target_compile_options(obsidian_warnings INTERFACE -Werror)
    endif()
endif()

# ---------------------------------------------------------------------------------------------
# Third party: Vulkan headers only. The backend loads the loader at runtime, exactly as Android
# and vendor loaders expect, so the client never links a Vulkan import library.
# ---------------------------------------------------------------------------------------------
add_library(obsidian_vulkan_headers INTERFACE)
# SYSTEM so third-party headers do not inherit the project's warning policy.
target_include_directories(obsidian_vulkan_headers SYSTEM INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan-headers/include)

include(cmake/ObsidianLibrary.cmake)

# ---------------------------------------------------------------------------------------------
# Embedded shaders. The Android APK has no shader directory to read at runtime, so the committed
# SPIR-V is compiled into the binary there; desktop builds still prefer files on disk when they are
# present, which keeps shader iteration a rebuild-free edit.
# ---------------------------------------------------------------------------------------------
set(OBSIDIAN_EMBEDDED_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(OBSIDIAN_EMBEDDED_SHADER_HEADER
    ${OBSIDIAN_EMBEDDED_SHADER_DIR}/obsidian_shaders_embedded.hpp)
set(OBSIDIAN_SPIRV_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders/spirv)
set(OBSIDIAN_EMBED_SHADER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_shaders.py)
set(OBSIDIAN_SPIRV_FILES)
foreach(module terrain.vert terrain.frag entity.vert entity.frag ui.vert ui.frag
        particle.vert particle.frag sky.vert sky.frag)
    list(APPEND OBSIDIAN_SPIRV_FILES ${OBSIDIAN_SPIRV_DIR}/${module}.spv)
endforeach()
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_custom_command(
        OUTPUT ${OBSIDIAN_EMBEDDED_SHADER_HEADER}
        COMMAND ${Python3_EXECUTABLE} ${OBSIDIAN_EMBED_SHADER_SCRIPT}
                ${OBSIDIAN_SPIRV_DIR} ${OBSIDIAN_EMBEDDED_SHADER_HEADER}
        DEPENDS ${OBSIDIAN_EMBED_SHADER_SCRIPT} ${OBSIDIAN_SPIRV_FILES}
        COMMENT "Embedding SPIR-V shader modules")
    add_custom_target(obsidian_embedded_shaders DEPENDS ${OBSIDIAN_EMBEDDED_SHADER_HEADER})
    set(OBSIDIAN_HAS_EMBEDDED_SHADERS TRUE)
else()
    message(STATUS "obsidian: python3 not found; embedded shaders disabled")
    set(OBSIDIAN_HAS_EMBEDDED_SHADERS FALSE)
endif()

# ---------------------------------------------------------------------------------------------
# Modules, bottom-up. A module can only see the targets it lists in DEPS.
# ---------------------------------------------------------------------------------------------
obsidian_add_library(base SRCS
    src/base/result.cpp
    src/base/log.cpp
    src/base/thread_pool.cpp
    src/base/time.cpp
    src/base/bytes.cpp
    src/base/json.cpp)

if(ANDROID AND TARGET obsidian_base)
    # logcat is how a device build reports anything at all; stderr goes nowhere there.
    target_link_libraries(obsidian_base PRIVATE log)
endif()

obsidian_add_library(math SRCS
    src/math/mat.cpp
    src/math/geom.cpp
    DEPS base)

obsidian_add_library(platform SRCS
    src/platform/platform.cpp
    src/platform/android.cpp
    src/platform/input.cpp
    src/platform/filesystem.cpp
    DEPS base math)

if(ANDROID AND TARGET obsidian_platform)
    # The Java shell's native half only exists in an APK build.
    target_sources(obsidian_platform PRIVATE src/platform/android_jni.cpp)
    target_compile_definitions(obsidian_platform PRIVATE
        OBSIDIAN_ANDROID_JAVA_PREFIX="${OBSIDIAN_ANDROID_JAVA_PREFIX}")
endif()

obsidian_add_library(gpu SRCS
    src/gpu/format.cpp
    src/gpu/shader.cpp
    src/gpu/vertex.cpp
    src/gpu/reference/reference_device.cpp
    src/gpu/reference/raster.cpp
    DEPS base math)
target_link_libraries(obsidian_gpu PUBLIC obsidian_vulkan_headers)
target_include_directories(obsidian_gpu SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan-headers/include)
target_compile_definitions(obsidian_gpu PUBLIC
    OBSIDIAN_HAS_VULKAN=$<BOOL:${OBSIDIAN_VULKAN}>)

if(OBSIDIAN_VULKAN)
    set(OBSIDIAN_VULKAN_SOURCES
        src/gpu/vulkan/loader.cpp
        src/gpu/vulkan/resources.cpp
        src/gpu/vulkan/swapchain.cpp
        src/gpu/vulkan/pipelines.cpp
        src/gpu/vulkan/device.cpp)
    set(OBSIDIAN_VULKAN_READY TRUE)
    foreach(source ${OBSIDIAN_VULKAN_SOURCES})
        if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${source})
            set(OBSIDIAN_VULKAN_READY FALSE)
        endif()
    endforeach()
    if(OBSIDIAN_VULKAN_READY)
        target_sources(obsidian_gpu PRIVATE ${OBSIDIAN_VULKAN_SOURCES})
        target_compile_definitions(obsidian_gpu PRIVATE OBSIDIAN_VULKAN_BACKEND=1)
    else()
        message(STATUS "obsidian_gpu: Vulkan backend staged out (sources not written yet)")
        target_compile_definitions(obsidian_gpu PRIVATE OBSIDIAN_VULKAN_BACKEND=0)
    endif()
endif()

obsidian_add_library(graph SRCS
    src/graph/render_graph.cpp
    DEPS base math gpu)

obsidian_add_library(world SRCS
    src/world/block.cpp
    src/world/chunk.cpp
    src/world/light.cpp
    src/world/world.cpp
    src/world/streaming.cpp
    DEPS base math)

obsidian_add_library(meshing SRCS
    src/meshing/chunk_mesher.cpp
    DEPS base math world gpu)

obsidian_add_library(sim SRCS
    src/sim/collision.cpp
    src/sim/player.cpp
    src/sim/interaction.cpp
    DEPS base math world)

obsidian_add_library(assets SRCS
    src/assets/image.cpp
    src/assets/texture_atlas.cpp
    src/assets/font.cpp
    src/assets/asset_manager.cpp
    DEPS base math gpu)

obsidian_add_library(render SRCS
    src/render/camera.cpp
    src/render/pipelines.cpp
    src/render/terrain_renderer.cpp
    src/render/ui_renderer.cpp
    src/render/renderer.cpp
    DEPS base math gpu graph world meshing assets)

obsidian_add_library(ui SRCS
    src/ui/theme.cpp
    src/ui/layout.cpp
    src/ui/screens.cpp
    src/ui/ui_runtime.cpp
    DEPS base math assets render)

obsidian_add_library(net SRCS
    src/net/frame_codec.cpp
    src/net/session_client.cpp
    src/net/control_client.cpp
    src/net/login_claims.cpp
    DEPS base)

obsidian_add_library(game SRCS
    src/core/settings.cpp
    src/core/frame_stats.cpp
    src/core/app.cpp
    DEPS base math platform gpu graph world meshing sim assets render ui net)

if(TARGET obsidian_render AND OBSIDIAN_HAS_EMBEDDED_SHADERS)
    # The render module owns the shader library, so the generated header belongs to it; every
    # consumer links the module and inherits the include directories and the define.
    add_dependencies(obsidian_render obsidian_embedded_shaders)
    target_include_directories(obsidian_render PUBLIC ${OBSIDIAN_EMBEDDED_SHADER_DIR})
    target_compile_definitions(obsidian_render PUBLIC OBSIDIAN_HAS_EMBEDDED_SHADERS=1)
endif()

# ---------------------------------------------------------------------------------------------
# Client executable. See `obsidian --help`.
# ---------------------------------------------------------------------------------------------
if(TARGET obsidian_game)
    if(ANDROID)
        # Android only executes code from packaged native libraries, so the client is a shared
        # library whose ANativeActivity_onCreate the system calls (see platform/android.cpp).
        add_library(obsidian SHARED src/main.cpp)
        target_link_libraries(obsidian PRIVATE obsidian_game obsidian_warnings android log)
        set_target_properties(obsidian PROPERTIES OUTPUT_NAME obsidian)
        # 16 KB page support, which Android 15 devices require.
        target_link_options(obsidian PRIVATE "-Wl,-z,max-page-size=16384")
    else()
        add_executable(obsidian src/main.cpp)
        target_link_libraries(obsidian PRIVATE obsidian_game obsidian_warnings)
    endif()
endif()

if(OBSIDIAN_BUILD_TOOLS AND TARGET obsidian_game)
    add_executable(obsidian_bench tools/bench_frame.cpp)
    target_link_libraries(obsidian_bench PRIVATE obsidian_game obsidian_warnings)

endif()

if(OBSIDIAN_BUILD_TOOLS AND TARGET obsidian_ui)
    add_executable(obsidian_ui_golden tools/ui_golden.cpp)
    target_link_libraries(obsidian_ui_golden PRIVATE obsidian_ui obsidian_render obsidian_gpu
        obsidian_warnings)

endif()

if(OBSIDIAN_BUILD_TOOLS)
    add_executable(obsidian_shader_check tools/shader_check.cpp)
    target_link_libraries(obsidian_shader_check PRIVATE obsidian_gpu obsidian_base
        obsidian_warnings)
endif()

if(OBSIDIAN_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

message(STATUS "Obsidian ${PROJECT_VERSION}: vulkan=${OBSIDIAN_VULKAN} tests=${OBSIDIAN_BUILD_TESTS} "
    "tools=${OBSIDIAN_BUILD_TOOLS} build_type=${CMAKE_BUILD_TYPE} android=${ANDROID}")
