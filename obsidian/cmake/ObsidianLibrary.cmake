# Helper that keeps every module header include path and dependency list in one line.
#
#   obsidian_add_library(<name> SRCS <files...> DEPS <targets...>)
#
# * Headers live in include/obsidian/<name>/ and are reachable as <obsidian/<name>/...>.
# * Every module is static: the client is one executable, so shared-library bounds would only add
#   PLT indirection to hot paths.
# * A module whose sources or dependencies do not exist yet is skipped with a status message, so
#   the tree builds while a module is being written and starts compiling it the moment its files
#   land. `OBSIDIAN_STRICT_MODULES=ON` turns a skip into a configure error, which is what CI uses.

function(obsidian_add_library name)
    cmake_parse_arguments(ARG "" "" "SRCS;DEPS" ${ARGN})

    foreach(source ${ARG_SRCS})
        if(NOT EXISTS ${PROJECT_SOURCE_DIR}/${source})
            if(OBSIDIAN_STRICT_MODULES)
                message(FATAL_ERROR "obsidian_${name}: missing source ${source}")
            endif()
            message(STATUS "obsidian_${name}: staged out (${source} not written yet)")
            return()
        endif()
    endforeach()

    # Module names in DEPS resolve to project targets; anything else passes through unchanged.
    set(LINK_DEPS "")
    foreach(dep ${ARG_DEPS})
        if(dep STREQUAL "")
            continue()
        endif()
        if(TARGET obsidian_${dep})
            list(APPEND LINK_DEPS obsidian_${dep})
        elseif(TARGET ${dep})
            list(APPEND LINK_DEPS ${dep})
        else()
            if(OBSIDIAN_STRICT_MODULES)
                message(FATAL_ERROR "obsidian_${name}: dependency ${dep} has no target")
            endif()
            message(STATUS "obsidian_${name}: staged out (dependency ${dep} not built yet)")
            return()
        endif()
    endforeach()

    add_library(obsidian_${name} STATIC ${ARG_SRCS})
    add_library(obsidian::${name} ALIAS obsidian_${name})
    target_include_directories(obsidian_${name} PUBLIC ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(obsidian_${name} PUBLIC ${LINK_DEPS})
    target_link_libraries(obsidian_${name} PRIVATE obsidian_warnings)
    set_target_properties(obsidian_${name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        OUTPUT_NAME obsidian_${name})
endfunction()
