# Test suite. Every module contributes cases; CTest runs one binary per module tier so a
# failure names the owning subsystem.
# copy_tests(<target> <library> <sources...>): one binary per module tier, so a failure names the
# subsystem that owns it and a test only links what it exercises.
function(copy_tests target library)
    set(sources ${ARGN})
    foreach(source ${sources})
        if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${source})
            message(FATAL_ERROR "missing test source ${source}")
        endif()
    endforeach()
    add_executable(${target} test_main.cpp ${sources})
    target_link_libraries(${target} PRIVATE ${library} obsidian_warnings)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    if(OBSIDIAN_SANITIZE)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined
            -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${target} COMMAND ${target})
endfunction()

copy_tests(obsidian_tests obsidian_math base_tests.cpp math_tests.cpp)
target_link_libraries(obsidian_tests PRIVATE obsidian_base)

copy_tests(obsidian_world_tests obsidian_world world_tests.cpp)
target_link_libraries(obsidian_world_tests PRIVATE obsidian_base obsidian_math)

# Renderer contracts that a black screen on a device came from: the atlas/bock tile mapping, the
# winding the pipelines declare to Vulkan, and the viewport a pass gets when it pins no render area.
if(TARGET obsidian_render)
    copy_tests(obsidian_render_tests obsidian_render render_tests.cpp)
    target_link_libraries(obsidian_render_tests PRIVATE obsidian_gpu obsidian_assets
        obsidian_world obsidian_base obsidian_math)
endif()
