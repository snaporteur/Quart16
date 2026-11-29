# check_no_float.cmake - fails if floating point appears in device code.
#
# Run by CTest as the `no_float_in_src` test:
#     cmake -DROOT=<repository root> "-DDATA_DIRS=<dir>|<dir>..." -P tests/check_no_float.cmake
#
# Scans every .c and .h below src/ (the engine and the game) and the generated
# data.c/.h of each DATA_DIRS directory: all the code that runs on the
# calculators (main*.c, workflow/ and tests/ may use floats). Comments and
# string literals are removed first, then the script looks for:
#   - the keywords `float` and `double` (this also catches <float.h>);
#   - floating-point literals such as 1.5, 2., .5, 1e3, 1.0f.

if(NOT DEFINED ROOT OR NOT DEFINED DATA_DIRS)
    message(FATAL_ERROR
        "usage: cmake -DROOT=<repository root> -DDATA_DIRS=<dirs> -P check_no_float.cmake")
endif()

file(GLOB_RECURSE files "${ROOT}/src/*.c" "${ROOT}/src/*.h")
if(NOT files)
    message(FATAL_ERROR "no source file below ${ROOT}/src")
endif()
string(REPLACE "|" ";" data_dirs "${DATA_DIRS}")
foreach(dir IN LISTS data_dirs)
    foreach(file IN ITEMS "${dir}/data.c" "${dir}/data.h")
        if(NOT EXISTS "${file}")
            message(FATAL_ERROR "${file} is missing: build the project first")
        endif()
        list(APPEND files "${file}")
    endforeach()
endforeach()

set(ident "A-Za-z0-9_")
set(patterns
    "(^|[^${ident}])(float|double)([^${ident}]|$)"
    "(^|[^${ident}.])[0-9]+\\.[0-9]*"
    "(^|[^${ident})])\\.[0-9]"
    "(^|[^${ident}.])[0-9]+[eE][+-]?[0-9]")

set(errors 0)
foreach(file IN LISTS files)
    file(READ "${file}" text)
    # Block comments, line comments, then string and character literals.
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" " " text "${text}")
    string(REGEX REPLACE "//[^\n]*" " " text "${text}")
    string(REGEX REPLACE "\"([^\"\\\\\n]|\\\\.)*\"" "\"\"" text "${text}")
    string(REGEX REPLACE "'([^'\\\\\n]|\\\\.)*'" "''" text "${text}")
    foreach(pattern IN LISTS patterns)
        string(REGEX MATCHALL "${pattern}" hits "${text}")
        foreach(hit IN LISTS hits)
            string(STRIP "${hit}" hit)
            file(RELATIVE_PATH rel "${ROOT}" "${file}")
            message("${rel}: floating point is not allowed here: '${hit}'")
            math(EXPR errors "${errors} + 1")
        endforeach()
    endforeach()
endforeach()

list(LENGTH files nfiles)
if(errors GREATER 0)
    message(FATAL_ERROR "${errors} floating-point use(s) found in device code")
endif()
message("no_float_in_src: ${nfiles} file(s) checked, no floating point")
