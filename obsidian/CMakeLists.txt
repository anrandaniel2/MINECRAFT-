cmake_minimum_required(VERSION 3.22)
project(Obsidian VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OBSIDIAN_BUILD_TESTS "Build Obsidian unit tests" ON)

# Pure logic with no Vulkan loader or platform dependency.
add_library(obsidian_core
  src/bridge/frame_codec.cpp
  src/render/device_selection.cpp
)
target_include_directories(obsidian_core PUBLIC src)
target_compile_options(obsidian_core PRIVATE -Wall -Wextra -Wpedantic)

# Vulkan enumeration needs the loader and headers; it is optional until the
# renderer bootstrap lands.
find_package(Vulkan QUIET)
if(Vulkan_FOUND)
  add_library(obsidian_vulkan src/render/vulkan_probe.cpp)
  target_link_libraries(obsidian_vulkan PUBLIC obsidian_core Vulkan::Vulkan)
  message(STATUS "Obsidian: Vulkan loader found, building vulkan_probe")
else()
  message(STATUS "Obsidian: Vulkan loader not found, skipping vulkan_probe")
endif()

if(OBSIDIAN_BUILD_TESTS)
  enable_testing()
  foreach(test_name frame_codec_test device_selection_test)
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE obsidian_core)
    add_test(NAME ${test_name} COMMAND ${test_name})
  endforeach()
endif()
