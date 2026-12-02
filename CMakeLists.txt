# tinyengine - one CMake project for every target: the desktop build (raylib),
# the host unit tests, the NumWorks N0120 app with its emulator and its UBSan
# host build, and the Casio Graph 90+E add-in. The build compiles the assets:
# there are no data files to regenerate by hand.
#
# With the presets (CMakePresets.json; list them with `cmake --list-presets`):
#   cmake --preset <name> && cmake --build --preset <name>
#   ctest --preset <name>                 # desktop, desktop-debug, strict, numworks-host
#
#   desktop, desktop-debug, strict        the raylib application and the tests
#   numworks                              the app: <name>.nwa and .bin
#   numworks-emu                          the same plus the N0120 emulator (QEMU)
#   numworks-host                         main_numworks.c on this computer, UBSan
#   casio, casio-bench                    <name>.g3a, TinyBench.g3a
#
# Without presets:
#   cmake -B build && cmake --build build -j
#   ctest --test-dir build --output-on-failure
#   fxsdk build-cg                        # the Casio add-in, in build-cg/
#
# Targets built on request (cmake --build --preset <name> --target <target>, or
# the build preset of the same name with dashes where there is one):
#   asset_report                               the asset compiler's budgets
#   bench_city_prof                            host benchmark with raster counters
#   numworks_size, numworks_install            section sizes, install over USB
#   numworks_emu_run, numworks_emu_shots       emulator: window, scripted run
#   numworks_host_run, numworks_host_shots     host build: window, scripted run
#
# Needs a C compiler and cargo (the asset compiler); raylib for the desktop
# application and the NumWorks host build. See platform/*/README.md for the
# device tools.
#
# Layout:
#   cmake/                    helper modules: compile settings, asset
#                             compilation, one module per platform, toolchains
#   workflow/CMakeLists.txt   the asset compiler, built for the host with cargo
#   src/engine/CMakeLists.txt tinyengine_core (+ _dbg and _prof for the host)
#   src/game/CMakeLists.txt   tinyengine_game: the game and its generated data
#   tests/CMakeLists.txt      test_*, bench_*, no_float_in_src
#   main.c                    the desktop front-end
#   main_numworks.c           the NumWorks front-end (platform/numworks/)
#   main_casio.c              the Casio front-end (platform/casio/)
#   platform/common/          code shared by the device front-ends
#
# Options:
#   E_TARGET             desktop, numworks or casio: defines E_TARGET_*. The
#                        default follows the toolchain (else desktop). numworks
#                        without a cross toolchain is the host build.
#   E_GAME_PROJECT       asset project of the game (default: the first
#                        projects/<game>/project.json, else tests/assets/project.json);
#                        its "name" names the programs built (<name> below)
#   E_GAME_START         where it starts instead (scene, scene:spawn, scene@x,z,yaw)
#   E_GAME_SCENES        its scenes instead of the project's, separated by commas
#   E_FAR_VIEW           the 52 m view: OFF (not compiled), ON (off at start, the
#                        default) or START (on at start)
#   E_WERROR             warnings are errors
#   E_STRICT_CONVERSION  -Wconversion -Wsign-conversion on device code
#   E_BUILD_TESTS        tests and benchmarks (default ON, OFF when cross compiling)
#   E_USE_CCACHE         compile through ccache when it is installed (default ON)
#   E_CARGO, E_CARGO_TARGET_DIR, E_CARGO_FLAGS   see workflow/CMakeLists.txt
#   E_NUMWORKS_*, E_SIM_*, E_UBSAN, TINYENGINE_*  see cmake/TinyEngine<platform>.cmake
#
# Generated data (data.c, data.h), in ${build}/generated/:
#   game/    E_GAME_PROJECT: the game
#   city/    tests/assets/project.json, the city (tests only)
#   small/   tests/assets/project.json from its scene `test` (tests only)
#   bends/   the same from `bends`, roads of any angle (tests only)
#   features/  the same from `features`, for the attacks, the pickups, the police and
#            the doors (tests only)
#   flow/    the same from `title`, with the city: title, intro, game (tests only)
cmake_minimum_required(VERSION 3.20)
project(tinyengine LANGUAGES C)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# --- Target platform ----------------------------------------------------------

# Each toolchain file sets a variable that names its platform.
if(DEFINED FXSDK_PLATFORM_LONG)         # fxSDK (`fxsdk build-cg` or the preset)
    set(toolchain_target casio)
elseif(E_NUMWORKS_TOOLCHAIN)            # cmake/toolchains/numworks.cmake
    set(toolchain_target numworks)
else()
    set(toolchain_target "")
endif()
if(toolchain_target)
    set(default_target ${toolchain_target})
else()
    set(default_target desktop)
endif()
set(E_TARGET "${default_target}" CACHE STRING "Target platform: desktop, numworks or casio")
set_property(CACHE E_TARGET PROPERTY STRINGS desktop numworks casio)
string(TOUPPER "${E_TARGET}" E_TARGET_UPPER)
if(NOT E_TARGET_UPPER MATCHES "^(DESKTOP|NUMWORKS|CASIO)$")
    message(FATAL_ERROR "E_TARGET must be desktop, numworks or casio (got '${E_TARGET}')")
endif()
if(toolchain_target AND NOT E_TARGET STREQUAL toolchain_target)
    message(FATAL_ERROR "this toolchain builds the ${toolchain_target} target, not '${E_TARGET}'")
endif()

if(CMAKE_CROSSCOMPILING)
    set(E_TESTS_DEFAULT OFF)
else()
    set(E_TESTS_DEFAULT ON)
endif()
set(E_FAR_VIEW ON CACHE STRING "The 52 m view: OFF, ON (off at start) or START (on at start)")
set_property(CACHE E_FAR_VIEW PROPERTY STRINGS OFF ON START)
if(E_FAR_VIEW STREQUAL "START")
    set(E_FAR_VIEW_VALUE 2)
elseif(E_FAR_VIEW)
    set(E_FAR_VIEW_VALUE 1)
else()
    set(E_FAR_VIEW_VALUE 0)
endif()
option(E_WERROR "Treat warnings as errors" OFF)
option(E_STRICT_CONVERSION "Add -Wconversion -Wsign-conversion for device code" OFF)
option(E_BUILD_TESTS "Build the host unit tests and benchmarks" ${E_TESTS_DEFAULT})
option(E_USE_CCACHE "Compile through ccache when it is installed" ON)

# Before any target: it initialises their C_COMPILER_LAUNCHER property.
if(E_USE_CCACHE AND NOT CMAKE_C_COMPILER_LAUNCHER)
    find_program(E_CCACHE ccache NO_CMAKE_FIND_ROOT_PATH DOC "ccache, to cache compilations")
    if(E_CCACHE)
        set(CMAKE_C_COMPILER_LAUNCHER "${E_CCACHE}")
        message(STATUS "Compiling through ${E_CCACHE}")
    endif()
endif()

include(TinyEngineTargets)
include(TinyEngineAssets)

# The platform module defines e_platform_settings() (flags of every C target,
# before they are declared) and e_platform_targets() (the front-end).
if(E_TARGET_UPPER STREQUAL "CASIO")
    include(TinyEngineCasio)
elseif(E_TARGET_UPPER STREQUAL "NUMWORKS")
    if(CMAKE_CROSSCOMPILING)
        include(TinyEngineNumWorks)
    else()
        include(TinyEngineNumWorksHost)
    endif()
else()
    include(TinyEngineDesktop)
endif()
e_platform_settings()

# --- Asset compiler and assets ------------------------------------------------

add_subdirectory(workflow)

# The datasets are declared here, apart from the directories that compile them
# (see e_add_assets).
# The game: E_GAME_PROJECT, else the first projects/<game>/project.json, else the
# tests' project (projects/ holds only TinyCity, the example, until games are added).
set(E_GAME_PROJECT "" CACHE STRING
    "Asset project file of the game (relative paths: from the repository root); empty: the first of projects/")
if(E_GAME_PROJECT)
    set(game_project_path "${E_GAME_PROJECT}")
else()
    file(GLOB game_projects RELATIVE "${PROJECT_SOURCE_DIR}" CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/projects/*/project.json")
    list(SORT game_projects)
    if(game_projects)
        list(GET game_projects 0 game_project_path)
    else()
        set(game_project_path "tests/assets/project.json")
        message(WARNING "no game in projects/: building the tests' project "
                        "(make one with the editor, or set E_GAME_PROJECT)")
    endif()
endif()
set(E_GENERATED_DIR "${PROJECT_BINARY_DIR}/generated")

get_filename_component(game_project "${game_project_path}" ABSOLUTE
    BASE_DIR "${PROJECT_SOURCE_DIR}")
# The game's name, from the "name" of its project file: the name of every
# program built (desktop executable, .nwa/.bin/.elf, .g3a) and of the app on
# the calculators. Without one, "tinyengine".
file(READ "${game_project}" game_project_json)
string(JSON E_GAME_NAME ERROR_VARIABLE game_name_error GET "${game_project_json}" name)
if(game_name_error)
    set(E_GAME_NAME tinyengine)
endif()
if(NOT E_GAME_NAME MATCHES "^[A-Za-z0-9_-]+$" OR E_GAME_NAME MATCHES "^.................")
    message(FATAL_ERROR "the name of ${game_project_path} must be 1 to 16 letters, digits, "
                        "'_' or '-' (got '${E_GAME_NAME}')")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${game_project}")
message(STATUS "Game: ${E_GAME_NAME}")
set(E_GAME_DATASET game)
set(E_GAME_DATA_DIR "${E_GENERATED_DIR}/${E_GAME_DATASET}")

set(E_GAME_START "" CACHE STRING
    "Where the game starts instead of the project's start: scene, scene:spawn or scene@x,z,yaw")
set(E_GAME_SCENES "" CACHE STRING
    "The scenes of the game instead of the project's, separated by commas")
e_add_assets(${E_GAME_DATASET} "${game_project}" START "${E_GAME_START}"
    SCENES "${E_GAME_SCENES}")
if(E_BUILD_TESTS)
    # A frozen copy of the demo's assets: editing a game in projects/ breaks no test.
    e_add_assets(city tests/assets/project.json)
    e_add_assets(small tests/assets/project.json START test SCENES test,test_room)
    e_add_assets(bends tests/assets/project.json START bends SCENES bends)
    e_add_assets(features tests/assets/project.json START features SCENES features)
    e_add_assets(flow tests/assets/project.json START title SCENES title,city)
endif()
e_add_asset_report(asset_report "${game_project}")

# --- Engine, game and front-end -----------------------------------------------

add_subdirectory(src/engine)
add_subdirectory(src/game)

e_platform_targets()

# --- Tests --------------------------------------------------------------------

if(E_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
