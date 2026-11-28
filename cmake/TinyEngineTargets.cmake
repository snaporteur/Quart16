# TinyEngineTargets.cmake - the compile settings shared by every C target.
#
#   e_setup_target(<target>)                 C99 and the project warnings
#   e_setup_device_target(<target>)          the same for code that runs on the
#                                            calculators (src/engine, src/game,
#                                            generated data): adds the
#                                            conversion warnings of
#                                            E_STRICT_CONVERSION
#   e_header_directories(<out_var> <h>...)   the directories of some headers, for
#                                            flat includes (#include "e_math.h")
#
# Options read here: E_WERROR, E_STRICT_CONVERSION.

include_guard(GLOBAL)

function(e_setup_target target)
    set_target_properties(${target} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow
            -Wstrict-prototypes -Wmissing-prototypes -Wvla)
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

function(e_header_directories out_var)
    set(directories)
    foreach(header IN LISTS ARGN)
        get_filename_component(directory "${header}" DIRECTORY)
        list(APPEND directories "${directory}")
    endforeach()
    list(REMOVE_DUPLICATES directories)
    set(${out_var} "${directories}" PARENT_SCOPE)
endfunction()
