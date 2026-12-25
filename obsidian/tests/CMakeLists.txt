# Test suite. Every module contributes cases; CTest runs one binary per module tier so a
# failure names the owning subsystem.
set(OBSIDIAN_TEST_SOURCES
    test_main.cpp
    base_tests.cpp
    math_tests.cpp)

foreach(source ${OBSIDIAN_TEST_SOURCES})
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${source})
        message(FATAL_ERROR "missing test source ${source}")
    endif()
endforeach()

add_executable(obsidian_tests ${OBSIDIAN_TEST_SOURCES})
target_link_libraries(obsidian_tests PRIVATE obsidian_math obsidian_base obsidian_warnings)
target_include_directories(obsidian_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(OBSIDIAN_SANITIZE)
    target_compile_options(obsidian_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(obsidian_tests PRIVATE -fsanitize=address,undefined)
endif()

add_test(NAME obsidian_tests COMMAND obsidian_tests)
