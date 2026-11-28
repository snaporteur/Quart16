# tinyengine - desktop build (raylib front-end) and host unit tests.
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
#   ctest --test-dir build --output-on-failure
#   ./build/tinyengine [--frames N] [--screenshot out.png]
#
# Targets:
#   tinyengine_core      static library: every .c below src/engine (globbed, so
#                        new engine files need no CMake change); E_DEBUG in
#                        Debug builds
#   tinyengine_core_dbg  the same sources, always built with E_DEBUG, for tests
#   tinyengine_game      object library: every .c below src/game (globbed) and data.c
#                        (desktop executable only; the tests build the game
#                        modules by inclusion, see tests/game_unity.h)
#   tinyengine           the raylib desktop executable (E_TARGET=desktop only)
#   test_*               one executable per tests/test_*.c, registered in CTest
#   no_float_in_src      CTest check that device code has no floating point
cmake_minimum_required(VERSION 3.16)
project(tinyengine LANGUAGES C)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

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

option(E_WERROR "Treat warnings as errors" OFF)
option(E_STRICT_CONVERSION "Add -Wconversion -Wsign-conversion for device code" OFF)
option(E_BUILD_TESTS "Build the host unit tests" ON)

# Flags shared by every C target of this project.
set(E_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
    -Wmissing-prototypes -Wvla)
if(E_WERROR)
    list(APPEND E_WARNINGS -Werror)
endif()

function(e_setup_target target)
    set_target_properties(${target} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE ${E_WARNINGS})
    endif()
endfunction()

# --- Engine core ------------------------------------------------------------

file(GLOB_RECURSE E_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.c")
file(GLOB_RECURSE E_CORE_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.h")
# Includes are flat: every directory holding an engine header is on the path.
set(E_CORE_INCLUDE_DIRS)
foreach(header IN LISTS E_CORE_HEADERS)
    get_filename_component(directory "${header}" DIRECTORY)
    list(APPEND E_CORE_INCLUDE_DIRS "${directory}")
endforeach()
list(REMOVE_DUPLICATES E_CORE_INCLUDE_DIRS)

# Device code (src/, data.c): optional stricter conversion warnings.
function(e_setup_device_target target)
    e_setup_target(${target})
    if(E_STRICT_CONVERSION AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wconversion -Wsign-conversion)
    endif()
endfunction()

function(e_add_core target)
    add_library(${target} STATIC ${E_CORE_SOURCES} ${E_CORE_HEADERS})
    target_include_directories(${target} PUBLIC ${E_CORE_INCLUDE_DIRS})
    target_compile_definitions(${target} PUBLIC E_TARGET_${E_TARGET_UPPER}=1)
    e_setup_device_target(${target})
endfunction()

e_add_core(tinyengine_core)
target_compile_definitions(tinyengine_core PUBLIC $<$<CONFIG:Debug>:E_DEBUG=1>)

# --- Game and data (desktop executable only) ---------------------------------

# An object library, so its objects are always linked: the engine calls
# g_init / g_update, and an archive could be skipped by an order-dependent
# linker before those references appear.
file(GLOB_RECURSE E_GAME_MODULES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/game/*.c"
                                                   "${CMAKE_CURRENT_SOURCE_DIR}/src/game/*.h")
add_library(tinyengine_game OBJECT data.c data.h ${E_GAME_MODULES})
target_include_directories(tinyengine_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/game"
    "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(tinyengine_game PUBLIC tinyengine_core)
e_setup_device_target(tinyengine_game)

# --- Desktop executable (raylib) --------------------------------------------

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
        e_setup_target(tinyengine)
    else()
        message(WARNING "raylib not found: the desktop executable is not built "
                        "(install raylib, e.g. `brew install raylib`)")
    endif()
endif()

# --- Tests --------------------------------------------------------------------

if(E_BUILD_TESTS)
    enable_testing()

    e_add_core(tinyengine_core_dbg)
    target_compile_definitions(tinyengine_core_dbg PUBLIC E_DEBUG=1)

    file(GLOB E_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c")
    foreach(test_source IN LISTS E_TEST_SOURCES)
        get_filename_component(test_name "${test_source}" NAME_WE)
        add_executable(${test_name} "${test_source}" tests/e_test.h)
        # The root: data.h, for the game modules a test includes.
        target_include_directories(${test_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests"
            "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(${test_name} PRIVATE tinyengine_core_dbg)
        if(NOT WIN32)
            target_link_libraries(${test_name} PRIVATE m)
        endif()
        e_setup_target(${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()

    add_test(NAME no_float_in_src
        COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_no_float.cmake)
endif()
