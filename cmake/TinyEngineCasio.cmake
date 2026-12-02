# TinyEngineCasio.cmake - the Casio Graph 90+E / fx-CG50 add-in (fxSDK and gint).
#
# Built from the repository root, either with the fxSDK helper:
#   fxsdk build-cg                                     # build directory build-cg/
#   fxsdk build-cg -c -B build-bench -DTINYENGINE_BENCH=ON    # TinyBench: configure
#   cmake --build build-bench -j                              # TinyBench: build
# or with the presets casio and casio-bench (cmake/toolchains/casio.cmake).
# (fxsdk passes its options on to cmake only after -c, so -c comes first.)
# Result, at the repository root: <name>.g3a (E_GAME_NAME), or TinyBench.g3a.
#
# Target:
#   tinyengine   the add-in (main_casio.c, platform/casio and platform/common)
#
# Options:
#   TINYENGINE_LIBPROF    use the separate libprof library for the microsecond
#                         clock. Only for a gint without <gint/prof.h> (gint 2.11
#                         and older); newer gint has the profiler built in and
#                         needs nothing. (OFF)
#   TINYENGINE_OVERCLOCK  run at gint's CLOCK_SPEED_F5 while the add-in is in
#                         front (ON; OFF keeps the OS clock)
#   TINYENGINE_BENCH      build "TinyBench" instead: a fixed-script benchmark at
#                         both clocks that writes TEBENCH.txt (turns on
#                         E_PROFILE_RASTER and libprof). Use its own build
#                         directory. (OFF)
#
# Without the fxSDK toolchain, E_TARGET=casio only builds the host tests with the
# Casio limits.

include_guard(GLOBAL)

macro(e_platform_settings)
    if(DEFINED FXSDK_PLATFORM_LONG)
        if(NOT "${FXSDK_PLATFORM_LONG}" STREQUAL "fxCG50")
            message(FATAL_ERROR
                "tinyengine targets the fx-CG50 / Graph 90+E: build with `fxsdk build-cg`")
        endif()
        option(TINYENGINE_LIBPROF "Use the separate libprof (gint <= 2.11)" OFF)
        option(TINYENGINE_OVERCLOCK "Run at CLOCK_SPEED_F5 while in front" ON)
        option(TINYENGINE_BENCH "Build the TinyBench benchmark add-in" OFF)
        if(TINYENGINE_BENCH)
            set(TINYENGINE_LIBPROF ON)
        endif()
        find_package(Gint 2.9 REQUIRED)

        # gnu99: gint's headers use GNU extensions; the engine itself sticks to C99.
        set(E_C_EXTENSIONS ON)
        set(E_C_WARNINGS -Wall -Wextra)
        # -O2 in every build type (a Casio build without it is unusable).
        set(CMAKE_C_FLAGS_RELEASE "")
        add_compile_options(-O2)
        # Every file is compiled like the ones that include gint's headers.
        get_target_property(gint_options Gint::Gint INTERFACE_COMPILE_OPTIONS)
        get_target_property(gint_definitions Gint::Gint INTERFACE_COMPILE_DEFINITIONS)
        add_compile_options(${gint_options})
        add_compile_definitions(${gint_definitions})

        if(TINYENGINE_OVERCLOCK)
            add_compile_definitions(CASIO_OVERCLOCK=1)
        endif()
        if(TINYENGINE_BENCH)
            add_compile_definitions(CASIO_BENCH=1 E_PROFILE_RASTER=1)
        endif()
        if(TINYENGINE_LIBPROF)
            add_compile_definitions(E_CASIO_LIBPROF=1)
        endif()
        e_use_relative_file_names()
    else()
        set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
    endif()
endmacro()

macro(e_platform_targets)
    if(DEFINED FXSDK_PLATFORM_LONG)
        e_add_casio_addin()
    else()
        message(STATUS "No fxSDK toolchain: host build with the Casio limits, no add-in "
                       "(use `fxsdk build-cg` or the casio preset)")
    endif()
endmacro()

function(e_add_casio_addin)
    include(GenerateG3A)
    set(casio "${PROJECT_SOURCE_DIR}/platform/casio")
    file(GLOB sources CONFIGURE_DEPENDS
        "${casio}/*.c" "${PROJECT_SOURCE_DIR}/platform/common/*.c")
    if(NOT TINYENGINE_BENCH)
        list(REMOVE_ITEM sources "${casio}/tinybench.c")
    endif()

    add_library(casio_frontend OBJECT "${PROJECT_SOURCE_DIR}/main_casio.c" ${sources})
    target_include_directories(casio_frontend PRIVATE "${casio}"
        "${PROJECT_SOURCE_DIR}/platform/common")
    target_link_libraries(casio_frontend PUBLIC tinyengine_game tinyengine_core)
    add_dependencies(casio_frontend tinyengine_assets_${E_GAME_DATASET})
    e_setup_device_target(casio_frontend)

    e_add_calculator_program(tinyengine casio_frontend)

    set(libraries)
    if(TINYENGINE_LIBPROF)
        # FindLibProf cannot read the version of a libprof built by hand, so fall
        # back to linking it by name. libprof uses gint, so it comes before it.
        find_package(LibProf 2.1 QUIET)
        if(LibProf_FOUND)
            list(APPEND libraries LibProf::LibProf)
        else()
            list(APPEND libraries -lprof-cg)
        endif()
    endif()
    target_link_libraries(tinyengine PRIVATE ${libraries} Gint::Gint)

    if(TINYENGINE_BENCH)
        set(name "TinyBench")
    else()
        set(name "${E_GAME_NAME}")
    endif()
    generate_g3a(TARGET tinyengine OUTPUT "${PROJECT_SOURCE_DIR}/${name}.g3a" NAME "${name}"
        ICONS "${casio}/assets-cg/icon-uns.png" "${casio}/assets-cg/icon-sel.png")
endfunction()
