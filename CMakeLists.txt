# tinyengine - desktop build (raylib front-end), assets and host unit tests.
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
#   ctest --test-dir build --output-on-failure
#   ./build/tinyengine [--frames N] [--screenshot out.png]
#   cmake --build build --target asset_report     # the asset compiler's budgets
#
# Needs a C compiler and cargo (the asset compiler); raylib for the desktop
# executable. The build compiles the assets: there are no data files to
# regenerate by hand.
#
# Layout:
#   cmake/                    helper modules (compile settings, asset compilation)
#   workflow/CMakeLists.txt   the asset compiler, built for the host with cargo
#   src/engine/CMakeLists.txt tinyengine_core (+ _dbg and _prof for the host)
#   src/game/CMakeLists.txt   tinyengine_game: the game and its generated data
#   tests/CMakeLists.txt      test_*, bench_*, no_float_in_src
#   main.c                    the desktop executable, below
#
# Options:
#   E_TARGET             desktop (default), numworks or casio: defines E_TARGET_*
#   E_GAME_PROJECT       asset project of the game (default assets/project.json)
#   E_WERROR             warnings are errors
#   E_STRICT_CONVERSION  -Wconversion -Wsign-conversion on device code
#   E_BUILD_TESTS        tests and benchmarks (default ON, OFF when cross compiling)
#   E_CARGO, E_CARGO_TARGET_DIR, E_CARGO_FLAGS   see workflow/CMakeLists.txt
#
# Generated data (data.c, data.h), in ${build}/generated/:
#   city/    assets/project.json: the game by default, and the city tests
#   game/    E_GAME_PROJECT, when it is not assets/project.json
#   small/   assets/test.project.json, the small test map (tests only)
cmake_minimum_required(VERSION 3.20)
project(tinyengine LANGUAGES C)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
# -O2 rather than CMake's default -O3: closer to what the device builds use.
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")

set(E_TARGET "desktop" CACHE STRING "Target platform: desktop, numworks or casio")
set_property(CACHE E_TARGET PROPERTY STRINGS desktop numworks casio)
string(TOUPPER "${E_TARGET}" E_TARGET_UPPER)
if(NOT E_TARGET_UPPER MATCHES "^(DESKTOP|NUMWORKS|CASIO)$")
    message(FATAL_ERROR "E_TARGET must be desktop, numworks or casio (got '${E_TARGET}')")
endif()

if(CMAKE_CROSSCOMPILING)
    set(E_TESTS_DEFAULT OFF)
else()
    set(E_TESTS_DEFAULT ON)
endif()
option(E_WERROR "Treat warnings as errors" OFF)
option(E_STRICT_CONVERSION "Add -Wconversion -Wsign-conversion for device code" OFF)
option(E_BUILD_TESTS "Build the host unit tests and benchmarks" ${E_TESTS_DEFAULT})

include(TinyEngineTargets)
include(TinyEngineAssets)

# --- Asset compiler and assets ------------------------------------------------

add_subdirectory(workflow)

# The datasets are declared here, apart from the directories that compile them
# (see e_add_assets).
set(E_GAME_PROJECT "assets/project.json" CACHE STRING
    "Asset project file of the game (relative paths: from the repository root)")
set(E_GENERATED_DIR "${PROJECT_BINARY_DIR}/generated")

get_filename_component(game_project "${E_GAME_PROJECT}" ABSOLUTE
    BASE_DIR "${PROJECT_SOURCE_DIR}")
if(game_project STREQUAL "${PROJECT_SOURCE_DIR}/assets/project.json")
    set(E_GAME_DATASET city)
else()
    set(E_GAME_DATASET game)
endif()
set(E_GAME_DATA_DIR "${E_GENERATED_DIR}/${E_GAME_DATASET}")

e_add_assets(${E_GAME_DATASET} "${game_project}")
if(E_BUILD_TESTS)
    if(NOT E_GAME_DATASET STREQUAL "city")
        e_add_assets(city assets/project.json)
    endif()
    e_add_assets(small assets/test.project.json)
endif()
e_add_asset_report(asset_report "${game_project}")

# --- Engine and game ----------------------------------------------------------

add_subdirectory(src/engine)
add_subdirectory(src/game)

# --- Desktop executable (raylib) ----------------------------------------------

if(E_TARGET_UPPER STREQUAL "DESKTOP")
    find_package(raylib CONFIG QUIET)
    if(TARGET raylib)
        set(E_RAYLIB raylib)
    else()
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(RAYLIB IMPORTED_TARGET raylib)
        endif()
        if(TARGET PkgConfig::RAYLIB)
            set(E_RAYLIB PkgConfig::RAYLIB)
        endif()
    endif()

    if(E_RAYLIB)
        add_executable(tinyengine main.c)
        target_link_libraries(tinyengine PRIVATE tinyengine_game tinyengine_core ${E_RAYLIB})
        add_dependencies(tinyengine tinyengine_assets_${E_GAME_DATASET})
        e_setup_target(tinyengine)
    else()
        message(WARNING "raylib not found: the desktop executable is not built "
                        "(install raylib, e.g. `brew install raylib`)")
    endif()
endif()

# --- Tests --------------------------------------------------------------------

if(E_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
