cmake_minimum_required(VERSION 3.22)

project(Obsidian VERSION 0.1.0 LANGUAGES C CXX)

# OBSIDIAN is a separate native client.  It neither links nor embeds the Rust
# reference renderer, and it does not duplicate the retained Go networking core.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(OBSIDIAN_BUILD_TESTS "Build Obsidian unit and integration tests" ON)
option(OBSIDIAN_BUILD_BENCHMARKS "Build CPU microbenchmarks" ON)
option(OBSIDIAN_BUILD_ANDROID "Build the Android native activity integration" OFF)
option(OBSIDIAN_ENABLE_VALIDATION "Enable Vulkan validation layers when available" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(OBSIDIAN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(OBSIDIAN_VULKAN_INCLUDE "${OBSIDIAN_ROOT}/third_party/vulkan/include")
if(NOT EXISTS "${OBSIDIAN_VULKAN_INCLUDE}/vulkan/vulkan.h")
  message(FATAL_ERROR "Vendored Vulkan headers are missing; restore obsidian/third_party/vulkan")
endif()

find_package(Threads REQUIRED)

set(OBSIDIAN_SHADER_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders" CACHE PATH
    "Directory for compiled OBSIDIAN SPIR-V shaders")
file(MAKE_DIRECTORY "${OBSIDIAN_SHADER_OUTPUT_DIR}")
find_program(OBSIDIAN_GLSLANG_VALIDATOR NAMES glslangValidator glslang)
if(ANDROID AND NOT OBSIDIAN_GLSLANG_VALIDATOR)
  message(FATAL_ERROR "Android builds require glslangValidator to compile the embedded terrain shaders")
endif()
if(ANDROID)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
endif()
set(OBSIDIAN_SPV_SHADERS)
foreach(shader IN ITEMS terrain.vert terrain.frag)
  set(source "${OBSIDIAN_ROOT}/shaders/${shader}")
  set(output "${OBSIDIAN_SHADER_OUTPUT_DIR}/${shader}.spv")
  if(OBSIDIAN_GLSLANG_VALIDATOR)
    get_filename_component(extension "${shader}" EXT)
    if(extension STREQUAL ".vert")
      set(stage vert)
    else()
      set(stage frag)
    endif()
    add_custom_command(
      OUTPUT "${output}"
      COMMAND "${OBSIDIAN_GLSLANG_VALIDATOR}" -V --target-env vulkan1.1
              -S "${stage}" "${source}" -o "${output}"
      DEPENDS "${source}"
      COMMENT "Compiling Obsidian ${shader} to SPIR-V"
      VERBATIM)
    list(APPEND OBSIDIAN_SPV_SHADERS "${output}")
  else()
    if(ANDROID)
      message(FATAL_ERROR "Android shader compilation is required")
    else()
      message(WARNING "glslangValidator was not found; supply OBSIDIAN_SHADER_OUTPUT_DIR with compiled SPIR-V")
    endif()
  endif()
endforeach()
add_custom_target(obsidian_shaders DEPENDS ${OBSIDIAN_SPV_SHADERS})

set(OBSIDIAN_ANDROID_SHADER_SOURCE "")
if(ANDROID)
  set(OBSIDIAN_ANDROID_SHADER_SOURCE
      "${CMAKE_CURRENT_BINARY_DIR}/generated/android/embedded_shaders.cpp")
  add_custom_command(
    OUTPUT "${OBSIDIAN_ANDROID_SHADER_SOURCE}"
    COMMAND "${Python3_EXECUTABLE}" "${OBSIDIAN_ROOT}/android/embed_shaders.py"
            --vertex "${OBSIDIAN_SHADER_OUTPUT_DIR}/terrain.vert.spv"
            --fragment "${OBSIDIAN_SHADER_OUTPUT_DIR}/terrain.frag.spv"
            --output "${OBSIDIAN_ANDROID_SHADER_SOURCE}"
    DEPENDS "${OBSIDIAN_ROOT}/android/embed_shaders.py" ${OBSIDIAN_SPV_SHADERS}
    COMMENT "Embedding OBSIDIAN terrain SPIR-V in the Android library"
    VERBATIM)
endif()

add_library(obsidian_core STATIC
  src/core/math.cpp
  src/core/input.cpp
  src/core/world.cpp
  src/core/mesh.cpp
  src/core/physics.cpp
  src/core/ui.cpp
  src/core/assets.cpp
  src/core/audio.cpp
)
target_include_directories(obsidian_core PUBLIC
  "${OBSIDIAN_ROOT}/include"
  "${OBSIDIAN_ROOT}/third_party"
  "${OBSIDIAN_ROOT}/third_party/stb"
)
target_link_libraries(obsidian_core PUBLIC Threads::Threads)
target_compile_options(obsidian_core PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

add_library(obsidian_bridge STATIC
  src/bridge/framing.cpp
  src/bridge/client.cpp
)
target_include_directories(obsidian_bridge PUBLIC
  "${OBSIDIAN_ROOT}/include"
  "${OBSIDIAN_ROOT}/third_party"
)
target_link_libraries(obsidian_bridge PUBLIC Threads::Threads)
target_compile_options(obsidian_bridge PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

# The loader is resolved at runtime.  This keeps the native library buildable on
# Android and desktop without requiring a link-time loader or a particular ICD.
add_library(obsidian_vulkan STATIC
  src/render/vulkan.cpp
  src/render/renderer.cpp
)
target_include_directories(obsidian_vulkan PUBLIC
  "${OBSIDIAN_ROOT}/include"
  "${OBSIDIAN_VULKAN_INCLUDE}"
)
if(ANDROID)
  target_sources(obsidian_vulkan PRIVATE "${OBSIDIAN_ANDROID_SHADER_SOURCE}")
  target_include_directories(obsidian_vulkan PRIVATE "${OBSIDIAN_ROOT}" "${OBSIDIAN_ROOT}/..")
endif()
target_link_libraries(obsidian_vulkan PUBLIC Threads::Threads)
target_compile_options(obsidian_vulkan PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)
if(UNIX)
  target_link_libraries(obsidian_vulkan PRIVATE ${CMAKE_DL_LIBS})
endif()
if(OBSIDIAN_ENABLE_VALIDATION)
  target_compile_definitions(obsidian_vulkan PRIVATE OBSIDIAN_ENABLE_VALIDATION=1)
endif()
add_dependencies(obsidian_vulkan obsidian_shaders)

add_executable(obsidian src/main.cpp)
target_include_directories(obsidian PRIVATE
  "${OBSIDIAN_ROOT}/include"
  "${OBSIDIAN_VULKAN_INCLUDE}"
  "${OBSIDIAN_ROOT}/third_party")
target_compile_definitions(obsidian PRIVATE
  OBSIDIAN_DEFAULT_SHADER_DIR="${OBSIDIAN_SHADER_OUTPUT_DIR}")
target_link_libraries(obsidian PRIVATE obsidian_core obsidian_bridge obsidian_vulkan)

if(ANDROID AND OBSIDIAN_BUILD_ANDROID)
  set(OBSIDIAN_APP_GLUE_DIR "${ANDROID_NDK}/sources/android/native_app_glue")
  if(NOT EXISTS "${OBSIDIAN_APP_GLUE_DIR}/android_native_app_glue.c")
    message(FATAL_ERROR "The Android native_app_glue sources are missing from the selected NDK")
  endif()
  add_library(obsidian_native_app_glue STATIC
    "${OBSIDIAN_APP_GLUE_DIR}/android_native_app_glue.c")
  target_include_directories(obsidian_native_app_glue PUBLIC "${OBSIDIAN_APP_GLUE_DIR}")
  add_library(obsidian_android SHARED android/android.cpp)
  set_target_properties(obsidian_android PROPERTIES OUTPUT_NAME "obsidian_android")
  target_include_directories(obsidian_android PRIVATE
    "${OBSIDIAN_ROOT}/include"
    "${OBSIDIAN_ROOT}"
    "${OBSIDIAN_VULKAN_INCLUDE}")
  target_link_libraries(obsidian_android PRIVATE
    obsidian_core obsidian_vulkan obsidian_native_app_glue android log)
  target_compile_options(obsidian_android PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)
endif()

if(OBSIDIAN_BUILD_TESTS)
  enable_testing()
  add_executable(obsidian_tests
    tests/test_main.cpp
    tests/core_tests.cpp
    tests/bridge_tests.cpp
    tests/render_tests.cpp
  )
  target_include_directories(obsidian_tests PRIVATE
    "${OBSIDIAN_ROOT}/include"
    "${OBSIDIAN_VULKAN_INCLUDE}"
    "${OBSIDIAN_ROOT}/third_party"
    "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  target_link_libraries(obsidian_tests PRIVATE obsidian_core obsidian_bridge obsidian_vulkan)
  add_test(NAME obsidian_unit COMMAND obsidian_tests)
  set_tests_properties(obsidian_unit PROPERTIES TIMEOUT 120)

  add_executable(obsidian_vulkan_smoke tests/vulkan_smoke.cpp)
  target_include_directories(obsidian_vulkan_smoke PRIVATE
    "${OBSIDIAN_ROOT}/include" "${OBSIDIAN_VULKAN_INCLUDE}")
  target_compile_definitions(obsidian_vulkan_smoke PRIVATE
    OBSIDIAN_TEST_SHADER_DIR="${OBSIDIAN_SHADER_OUTPUT_DIR}")
  target_link_libraries(obsidian_vulkan_smoke PRIVATE obsidian_vulkan)
  add_test(NAME obsidian_vulkan_smoke COMMAND obsidian_vulkan_smoke)
  set_tests_properties(obsidian_vulkan_smoke PROPERTIES
    TIMEOUT 120
    SKIP_RETURN_CODE 77)
endif()

if(OBSIDIAN_BUILD_BENCHMARKS)
  add_executable(obsidian_benchmark tools/benchmark.cpp)
  target_link_libraries(obsidian_benchmark PRIVATE obsidian_core obsidian_bridge)
endif()

install(TARGETS obsidian obsidian_core obsidian_bridge obsidian_vulkan
  RUNTIME DESTINATION bin
  ARCHIVE DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
