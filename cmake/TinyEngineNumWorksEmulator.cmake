# TinyEngineNumWorksEmulator.cmake - the N0120 emulator
# (platform/numworks/emu): the device code on QEMU's Cortex-M7, timed at 550 MHz.
# Part of the NumWorks cross build.
#
# Three parts (emu/nwemu.h): the guest (the very objects of the app, plus startup
# code and EADK calls), a QEMU plugin holding the time model, and the host
# program that shows the screen. The plugin and the host program run on this
# computer, so they are built with its compiler, not with the toolchain's. The
# hardware parameters are NW_* environment variables (emu/host.c).
#
# Targets (by default only with E_NUMWORKS_EMULATOR, as in the numworks-emu
# preset):
#   numworks_emu        tinyengine_emu.elf, nwplugin.so and nwemu
#   numworks_emu_run    runs them in a window, at the calculator's speed
#   numworks_emu_shots  scripted headless run: timing report, PNGs in shots/
#
# Needs qemu (with capstone and glib), raylib and pkg-config, from Homebrew.
#
# Cache variables:
#   E_HOST_CC       compiler of the host parts (cc)
#   E_HOMEBREW      prefix holding qemu-plugin.h and capstone
#   E_RAYLIB_ROOT   prefix of raylib

include_guard(GLOBAL)
include(TinyEngineNumWorksRuns)

# <out_var> <candidate>... -> the first candidate that is a directory, else empty.
function(e_first_directory out_var)
    foreach(directory IN LISTS ARGN)
        if(IS_DIRECTORY "${directory}")
            set(${out_var} "${directory}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out_var} "" PARENT_SCOPE)
endfunction()

function(e_add_numworks_emulator)
    e_first_directory(homebrew /opt/homebrew /usr/local)
    e_first_directory(raylib_root /opt/homebrew/opt/raylib /usr/local/opt/raylib)
    set(E_HOMEBREW "${homebrew}" CACHE PATH "Prefix of qemu-plugin.h and capstone")
    set(E_RAYLIB_ROOT "${raylib_root}" CACHE PATH "Prefix of raylib, for the emulator")

    # NO_CMAKE_FIND_ROOT_PATH everywhere: these are the host's.
    find_program(E_HOST_CC cc NO_CMAKE_FIND_ROOT_PATH DOC "C compiler of this computer")
    find_program(E_PKG_CONFIG NAMES pkg-config pkgconf NO_CMAKE_FIND_ROOT_PATH)
    find_path(E_QEMU_PLUGIN_INCLUDE qemu-plugin.h HINTS "${E_HOMEBREW}/include"
        NO_CMAKE_FIND_ROOT_PATH)
    find_path(E_HOST_RAYLIB_INCLUDE raylib.h HINTS "${E_RAYLIB_ROOT}/include"
        NO_CMAKE_FIND_ROOT_PATH)
    set(glib_result 1)
    if(E_PKG_CONFIG)
        execute_process(COMMAND "${E_PKG_CONFIG}" --cflags glib-2.0
            OUTPUT_VARIABLE glib_cflags OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE glib_result ERROR_QUIET)
        execute_process(COMMAND "${E_PKG_CONFIG}" --libs glib-2.0
            OUTPUT_VARIABLE glib_libs OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()

    set(missing)
    if(NOT E_HOST_CC)
        list(APPEND missing "a host C compiler")
    endif()
    if(NOT glib_result EQUAL 0)
        list(APPEND missing "pkg-config and glib")
    endif()
    if(NOT E_QEMU_PLUGIN_INCLUDE)
        list(APPEND missing "qemu-plugin.h (qemu)")
    endif()
    if(NOT E_HOST_RAYLIB_INCLUDE)
        list(APPEND missing "raylib")
    endif()
    if(missing)
        string(REPLACE ";" ", " missing "${missing}")
        if(E_NUMWORKS_EMULATOR)
            message(FATAL_ERROR "the N0120 emulator needs ${missing} "
                "(brew install qemu raylib pkg-config)")
        endif()
        message(STATUS "N0120 emulator targets left out: missing ${missing}")
        return()
    endif()
    separate_arguments(glib_cflags UNIX_COMMAND "${glib_cflags}")
    separate_arguments(glib_libs UNIX_COMMAND "${glib_libs}")

    set(emu "${PROJECT_SOURCE_DIR}/platform/numworks/emu")
    set(sim "${PROJECT_SOURCE_DIR}/platform/numworks/sim")

    # The guest: the app's objects, linked for the emulated memory map with the
    # same RAM limit as the calculator (an app that does not fit fails here too).
    e_add_calculator_program(numworks_emu_guest numworks_frontend)
    target_sources(numworks_emu_guest PRIVATE "${emu}/guest.c")
    set_target_properties(numworks_emu_guest PROPERTIES OUTPUT_NAME tinyengine_emu
        SUFFIX ".elf" RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
        EXCLUDE_FROM_ALL ON LINK_DEPENDS "${emu}/guest.ld")
    target_include_directories(numworks_emu_guest PRIVATE "${emu}"
        "${PROJECT_SOURCE_DIR}/platform/numworks")
    target_link_options(numworks_emu_guest PRIVATE -nostartfiles -Wl,--gc-sections
        "-Wl,--defsym=NW_RAM_LENGTH=${E_NUMWORKS_RAM_LENGTH}" -T "${emu}/guest.ld")
    e_setup_device_target(numworks_emu_guest)

    set(host_flags -std=gnu11 -O2 -g -Wall -Wextra "-I${emu}")
    file(GLOB headers CONFIGURE_DEPENDS "${emu}/*.h" "${sim}/*.h")
    file(GLOB plugin_sources CONFIGURE_DEPENDS "${emu}/*.c")
    list(REMOVE_ITEM plugin_sources "${emu}/guest.c" "${emu}/host.c")
    file(GLOB sim_sources CONFIGURE_DEPENDS "${sim}/*.c")

    set(plugin "${PROJECT_BINARY_DIR}/nwplugin.so")
    set(plugin_libs "-L${E_HOMEBREW}/lib" -lcapstone ${glib_libs})
    if(CMAKE_HOST_APPLE)
        # The qemu_plugin_* functions are in the qemu binary that loads the plugin.
        list(APPEND plugin_libs -undefined dynamic_lookup)
    endif()
    add_custom_command(OUTPUT "${plugin}"
        COMMAND "${E_HOST_CC}" ${host_flags} -fPIC -shared "-I${E_QEMU_PLUGIN_INCLUDE}"
                "-I${E_HOMEBREW}/include" ${glib_cflags} ${plugin_sources} ${plugin_libs}
                -o "${plugin}"
        DEPENDS ${plugin_sources} ${headers}
        COMMENT "Building the QEMU plugin (host compiler)"
        VERBATIM)

    set(host "${PROJECT_BINARY_DIR}/nwemu")
    set(raylib_libs -lraylib -lm)
    if(E_RAYLIB_ROOT)
        list(PREPEND raylib_libs "-L${E_RAYLIB_ROOT}/lib")
    endif()
    if(CMAKE_HOST_APPLE)
        list(APPEND raylib_libs -framework OpenGL -framework Cocoa -framework IOKit
            -framework CoreVideo)
    endif()
    # The compile options hold "-framework X" pairs, which must not be merged.
    add_custom_command(OUTPUT "${host}"
        COMMAND "${E_HOST_CC}" ${host_flags} -DEADK_SIM_NO_REPORT "-I${sim}"
                "-I${E_HOST_RAYLIB_INCLUDE}" "${emu}/host.c" ${sim_sources} ${raylib_libs}
                -o "${host}"
        DEPENDS "${emu}/host.c" ${sim_sources} ${headers}
        COMMENT "Building the emulator window (host compiler)"
        VERBATIM)

    if(E_NUMWORKS_EMULATOR)
        set(all ALL)
    else()
        set(all)
    endif()
    add_custom_target(numworks_emu ${all} DEPENDS "${plugin}" "${host}")
    add_dependencies(numworks_emu numworks_emu_guest)

    e_add_numworks_runs(numworks_emu COMMAND "${host}" "${plugin}"
        "$<TARGET_FILE:numworks_emu_guest>" "${E_NUMWORKS_RAM_LENGTH}")
endfunction()
