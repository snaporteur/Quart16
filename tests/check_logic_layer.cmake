# check_logic_layer.cmake - fails if the core of the logic module knows the gameplay modules.
#
# Run by CTest as the `logic_knows_no_gameplay` test:
#     cmake -DROOT=<repository root> -P tests/check_logic_layer.cmake
# src/engine/logic may only include what another kind of game would have too.

set(allowed e_logic.h e_logic_internal.h e_engine.h e_memory.h e_save.h string.h)
file(GLOB files "${ROOT}/src/engine/logic/*.c" "${ROOT}/src/engine/logic/*.h")
if(NOT files)
    message(FATAL_ERROR "no source file in ${ROOT}/src/engine/logic")
endif()
foreach(file IN LISTS files)
    file(STRINGS "${file}" lines REGEX "^#include")
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "^#include [\"<]([^\">]+)[\">].*" "\\1" header "${line}")
        list(FIND allowed "${header}" found)
        if(found EQUAL -1)
            message(SEND_ERROR "${file} includes ${header}")
        endif()
    endforeach()
endforeach()
