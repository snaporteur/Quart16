# TinyEngineTargets.cmake - the compile settings shared by every C target.
#
#   e_setup_target(<target>)                 C99 and the project warnings
#   e_setup_device_target(<target>)          the same for code that runs on the
#                                            calculators (src/engine, src/game,
#                                            generated data): adds the
#                                            conversion warnings of
#                                            E_STRICT_CONVERSION
#   e_add_calculator_program(<target> <front-end>)
#                                            a calculator program (cross builds):
#                                            the objects of the engine, the game
#                                            and the front-end (an object
#                                            library), linked in that order
#   e_header_directories(<out_var> <h>...)   the directories of some headers, for
#                                            flat includes (#include "e_math.h")
#   e_find_raylib(<out_var>)                 the raylib target to link, from its
#                                            CMake package or pkg-config; empty
#                                            when raylib is not installed
#   e_use_relative_file_names()              macro: __FILE__ is relative to the
#                                            repository root, so binaries do not
#                                            carry the path they were built in
#
# Variables read here, which a platform module may change:
#   E_C_WARNINGS     warning flags of every C target
#   E_C_EXTENSIONS   ON builds gnu99 instead of c99
# Options read here: E_WERROR, E_STRICT_CONVERSION.

include_guard(GLOBAL)

set(E_C_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes
    -Wvla)
set(E_C_EXTENSIONS OFF)

function(e_setup_target target)
    set_target_properties(${target} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON
        C_EXTENSIONS ${E_C_EXTENSIONS})
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE ${E_C_WARNINGS})
        if(E_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(e_setup_device_target target)
    e_setup_target(${target})
    if(E_STRICT_CONVERSION AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wconversion -Wsign-conversion)
    endif()
endfunction()

# The objects are the sources of the executable, so all of them are on the link
# line in this order: the engine's code stays in one block, and the strong
# platform hooks of the front-end replace the weak ones of e_hooks.c.
# LINKER_LANGUAGE is needed because the target compiles nothing itself.
function(e_add_calculator_program target frontend)
    add_executable(${target}
        $<TARGET_OBJECTS:tinyengine_core>
        $<TARGET_OBJECTS:tinyengine_game>
        $<TARGET_OBJECTS:${frontend}>)
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE C)
endfunction()

function(e_header_directories out_var)
    set(directories)
    foreach(header IN LISTS ARGN)
        get_filename_component(directory "${header}" DIRECTORY)
        list(APPEND directories "${directory}")
    endforeach()
    list(REMOVE_DUPLICATES directories)
    set(${out_var} "${directories}" PARENT_SCOPE)
endfunction()

# The imported targets live in the calling directory.
macro(e_find_raylib out_var)
    set(${out_var} "")
    find_package(raylib CONFIG QUIET)
    if(TARGET raylib)
        set(${out_var} raylib)
    else()
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(RAYLIB IMPORTED_TARGET raylib)
        endif()
        if(TARGET PkgConfig::RAYLIB)
            set(${out_var} PkgConfig::RAYLIB)
        endif()
    endif()
endmacro()

macro(e_use_relative_file_names)
    include(CheckCCompilerFlag)
    check_c_compiler_flag("-fmacro-prefix-map=/from=/to" E_HAS_MACRO_PREFIX_MAP)
    if(E_HAS_MACRO_PREFIX_MAP)
        add_compile_options("-fmacro-prefix-map=${PROJECT_SOURCE_DIR}/=")
    endif()
endmacro()
