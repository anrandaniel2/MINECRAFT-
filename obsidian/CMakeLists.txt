cmake_minimum_required(VERSION 3.22)
project(Obsidian VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OBSIDIAN_BUILD_TESTS "Build Obsidian unit tests" ON)

# Pure logic with no Vulkan loader or platform dependency.
add_library(obsidian_core
  src/bridge/endpoint.cpp
  src/bridge/frame_codec.cpp
  src/bridge/session_client.cpp
  src/render/device_selection.cpp
  src/support/sha256.cpp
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
  set(obsidian_core_tests frame_codec_test device_selection_test sha256_test endpoint_test session_client_test)
  foreach(test_name ${obsidian_core_tests})
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE obsidian_core)
    add_test(NAME ${test_name} COMMAND ${test_name})
  endforeach()

  if(Vulkan_FOUND)
    add_executable(vulkan_probe_test tests/vulkan_probe_test.cpp)
    target_link_libraries(vulkan_probe_test PRIVATE obsidian_vulkan)
    add_test(NAME vulkan_probe_test COMMAND vulkan_probe_test)
  endif()
endif()
