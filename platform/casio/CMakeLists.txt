# fxSDK build of the tinyengine add-in for the Casio Graph 90+E / fx-CG50.
#
# Configure and build from this directory (fxsdk provides the sh-elf toolchain
# file and the module path that has GenerateG3A and FindGint):
#
#   cd platform/casio && fxsdk build-cg
#
# Result: platform/casio/TinyEngine.g3a. Copy it to the calculator's storage
# memory over USB. See README.md here and docs/devices.md.
#
# Options (fxsdk build-cg -DNAME=VALUE ...):
#   TINYENGINE_LIBPROF=ON  use the separate libprof library for the
#                          microsecond clock. Only for a gint without
#                          <gint/prof.h> (gint 2.11 and older); newer gint has
#                          the profiler built in and needs nothing.
#   TINYENGINE_OVERCLOCK=ON  run at gint's CLOCK_SPEED_F5 while the add-in is
#                          in front (default ON; OFF keeps the OS clock).
#   TINYENGINE_BENCH=ON    build "TinyBench.g3a" instead: a fixed-script
#                          benchmark at both clocks that writes TEBENCH.txt
#                          (turns on E_PROFILE_RASTER and libprof). Use a
#                          separate build folder, e.g.
#                          fxsdk build-cg -B build-bench -DTINYENGINE_BENCH=ON

cmake_minimum_required(VERSION 3.15)
project(TinyEngineCasio C)

include(GenerateG3A)
find_package(Gint 2.9 REQUIRED)

if(NOT "${FXSDK_PLATFORM_LONG}" STREQUAL "fxCG50")
    message(FATAL_ERROR "tinyengine targets the fx-CG50 / Graph 90+E: build with `fxsdk build-cg`")
endif()

option(TINYENGINE_LIBPROF "Use the separate libprof (gint <= 2.11)" OFF)
option(TINYENGINE_OVERCLOCK "Run at CLOCK_SPEED_F5 while in front" ON)
option(TINYENGINE_BENCH "Build the TinyBench benchmark add-in" OFF)
if(TINYENGINE_BENCH)
    set(TINYENGINE_LIBPROF ON)
endif()

set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# The engine (every src/*.c, globbed like the root CMakeLists), the game
# (game.c and every g_*.c module, globbed too), its data and the Casio
# front-end.
file(GLOB ENGINE_SOURCES CONFIGURE_DEPENDS "${ROOT}/src/*.c")
file(GLOB GAME_MODULES CONFIGURE_DEPENDS "${ROOT}/g_*.c")
set(SOURCES
    ${ENGINE_SOURCES}
    "${ROOT}/game.c"
    ${GAME_MODULES}
    "${ROOT}/data.c"
    "${ROOT}/main_casio.c"
)

add_executable(tinyengine ${SOURCES})
target_include_directories(tinyengine PRIVATE "${ROOT}/src" "${ROOT}")
target_compile_definitions(tinyengine PRIVATE E_TARGET_CASIO=1)
# gnu99: gint's headers use GNU extensions; the engine itself sticks to C99.
set_target_properties(tinyengine PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
target_compile_options(tinyengine PRIVATE -O2 -Wall -Wextra)
if(TINYENGINE_OVERCLOCK)
    target_compile_definitions(tinyengine PRIVATE CASIO_OVERCLOCK=1)
endif()
if(TINYENGINE_BENCH)
    target_compile_definitions(tinyengine PRIVATE CASIO_BENCH=1 E_PROFILE_RASTER=1)
endif()

if(TINYENGINE_LIBPROF)
    # FindLibProf cannot read the version of a libprof built by hand (as on
    # the dev Mac, see README.md), so fall back to linking it by name.
    find_package(LibProf 2.1 QUIET)
    target_compile_definitions(tinyengine PRIVATE E_CASIO_LIBPROF=1)
    # libprof uses gint, so it comes first on the link line.
    if(LibProf_FOUND)
        target_link_libraries(tinyengine LibProf::LibProf Gint::Gint)
    else()
        target_link_libraries(tinyengine -lprof-cg Gint::Gint)
    endif()
else()
    target_link_libraries(tinyengine Gint::Gint)
endif()

if(TINYENGINE_BENCH)
    generate_g3a(TARGET tinyengine OUTPUT "TinyBench.g3a"
        NAME "TinyBench" ICONS assets-cg/icon-uns.png assets-cg/icon-sel.png)
else()
    generate_g3a(TARGET tinyengine OUTPUT "TinyEngine.g3a"
        NAME "TinyEngine" ICONS assets-cg/icon-uns.png assets-cg/icon-sel.png)
endif()
