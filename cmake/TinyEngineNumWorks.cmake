# TinyEngineNumWorks.cmake - the NumWorks external app, cross compiled with
# cmake/toolchains/numworks.cmake (presets numworks and numworks-emu), and its
# emulator (TinyEngineNumWorksEmulator.cmake). The build follows NumWorks'
# epsilon-sample-app-c; the NumWorks SDK (eadk.h, the device flags, the linker
# scripts, the icon converter and the USB installer) is the npm package nwlink.
#
# Targets (outputs at the top of the build directory):
#   numworks          (default) <name>.nwa, and <name>.bin linked against
#                     the calculator's external-app RAM: an app that does not
#                     fit fails here
#   numworks_elf      <name>.elf
#   numworks_size     <name>.elf and its section sizes (RAM = .data + .bss)
#   numworks_install  installs <name>.nwa on a calculator over USB. It
#                     replaces the external apps already installed.
#
# Cache variables:
#   E_NUMWORKS_NWLINK_VERSION  nwlink's version (1.0.0; 0.0.16 crashes under a
#                              recent Node)
#   E_NUMWORKS_NWLINK          the nwlink command; empty means
#                              "npx --yes -- nwlink@<version>", which downloads
#                              nwlink on first use
#   E_NUMWORKS_EADK_CFLAGS     device compiler flags; empty means ask nwlink
#   E_NUMWORKS_EADK_LDFLAGS    device linker flags; empty means ask nwlink
#   E_NUMWORKS_RAM_START       external-app RAM of the calculator
#   E_NUMWORKS_RAM_LENGTH
#   E_NUMWORKS_OPT             optimisation flags (-O2)
#   E_NUMWORKS_LTO             link-time optimisation (OFF)
#   E_NUMWORKS_GC              drop unused sections (ON)
#   E_NUMWORKS_EMULATOR        build the emulator by default too (OFF)

include_guard(GLOBAL)
include(TinyEngineNumWorksEmulator)

# <kind: cflags|ldflags> -> the flags as a list: the override, else the answer of
# `nwlink eadk-<kind>-device`, asked once and kept in the cache.
function(e_nwlink_flags kind out_var)
    string(TOUPPER "${kind}" upper)
    if(NOT E_NUMWORKS_EADK_${upper} STREQUAL "")
        separate_arguments(flags UNIX_COMMAND "${E_NUMWORKS_EADK_${upper}}")
        set(${out_var} "${flags}" PARENT_SCOPE)
        return()
    endif()

    set(stale FALSE)
    if(NOT "${E_NUMWORKS_NWLINK_KEY_${upper}}" STREQUAL "${E_NWLINK_COMMAND}")
        set(stale TRUE)
    endif()
    # nwlink's eadk.h lives in npm's cache, which may have been cleared.
    separate_arguments(flags UNIX_COMMAND "${E_NUMWORKS_NWLINK_FLAGS_${upper}}")
    foreach(flag IN LISTS flags)
        if(flag MATCHES "^-I(.+)$" AND NOT IS_DIRECTORY "${CMAKE_MATCH_1}")
            set(stale TRUE)
        endif()
    endforeach()

    if(stale)
        message(STATUS "Asking nwlink for the device ${kind}")
        execute_process(COMMAND ${E_NWLINK_COMMAND} eadk-${kind}-device
            OUTPUT_VARIABLE answer OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE result)
        if(NOT result EQUAL 0 OR answer STREQUAL "")
            message(FATAL_ERROR "nwlink eadk-${kind}-device failed (${result}). The command "
                "is: ${E_NWLINK_COMMAND}. See platform/numworks/README.md.")
        endif()
        set(E_NUMWORKS_NWLINK_FLAGS_${upper} "${answer}" CACHE INTERNAL "")
        set(E_NUMWORKS_NWLINK_KEY_${upper} "${E_NWLINK_COMMAND}" CACHE INTERNAL "")
        separate_arguments(flags UNIX_COMMAND "${answer}")
    endif()
    set(${out_var} "${flags}" PARENT_SCOPE)
endfunction()

macro(e_platform_settings)
    set(E_NUMWORKS_NWLINK_VERSION "1.0.0" CACHE STRING "Version of nwlink, the NumWorks SDK")
    set(E_NUMWORKS_NWLINK "" CACHE STRING
        "nwlink command (empty: npx --yes -- nwlink@<version>)")
    set(E_NUMWORKS_EADK_CFLAGS "" CACHE STRING "Device compiler flags (empty: ask nwlink)")
    set(E_NUMWORKS_EADK_LDFLAGS "" CACHE STRING "Device linker flags (empty: ask nwlink)")
    # External-app RAM of the calculator, read over USB from Epsilon 22.2.8
    # (externalAppsRamStart/End). nwlink links against 256 KB by default and only
    # relinks against the real range at install time, so an app whose .bss does
    # not fit builds fine and then fails to install ("linker.ld:61 cannot move
    # location counter backwards"). Linking the .bin with the real range catches
    # it at build time.
    set(E_NUMWORKS_RAM_START "0x240129A8" CACHE STRING "Start of the external-app RAM")
    set(E_NUMWORKS_RAM_LENGTH "149080" CACHE STRING "Size of the external-app RAM, in bytes")
    set(E_NUMWORKS_OPT "-O2" CACHE STRING "Optimisation flags of the device build")
    # LTO off, like NumWorks' official C sample and the app known to run on the
    # owner's calculator. It builds, but has never been run on a device.
    option(E_NUMWORKS_LTO "Link-time optimisation of the device build" OFF)
    option(E_NUMWORKS_GC "Drop the unused sections of the device build" ON)
    option(E_NUMWORKS_EMULATOR "Build the N0120 emulator by default" OFF)

    if(E_NUMWORKS_NWLINK STREQUAL "")
        find_program(E_NPX npx NO_CMAKE_FIND_ROOT_PATH DOC "npx, to run nwlink")
        if(NOT E_NPX)
            message(FATAL_ERROR "npx not found: install Node.js (brew install node), "
                "or set E_NUMWORKS_NWLINK to the nwlink command.")
        endif()
        set(E_NWLINK_COMMAND "${E_NPX}" --yes -- "nwlink@${E_NUMWORKS_NWLINK_VERSION}")
    else()
        separate_arguments(E_NWLINK_COMMAND UNIX_COMMAND "${E_NUMWORKS_NWLINK}")
    endif()
    e_nwlink_flags(cflags eadk_cflags)
    e_nwlink_flags(ldflags E_EADK_LDFLAGS)

    set(E_C_WARNINGS -Wall -Wextra)
    set(CMAKE_C_FLAGS_RELEASE "${E_NUMWORKS_OPT}")

    # Used to compile and to link, the emulator's guest included.
    set(device_flags -ggdb)
    if(E_NUMWORKS_GC)
        list(APPEND device_flags -fdata-sections -ffunction-sections)
    endif()
    if(E_NUMWORKS_LTO)
        list(APPEND device_flags -flto -fno-fat-lto-objects -fwhole-program
            -fvisibility=internal)
    endif()
    list(APPEND device_flags ${eadk_cflags})
    add_compile_options(${device_flags})
    add_link_options(${device_flags} --specs=nano.specs)
    e_use_relative_file_names()
endmacro()

macro(e_platform_targets)
    e_add_numworks_app()
    e_add_numworks_emulator()
endmacro()

function(e_add_numworks_app)
    # The front-end, apart from the app so that the emulator links the very same
    # objects.
    file(GLOB common_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/platform/common/*.c")
    add_library(numworks_frontend OBJECT "${PROJECT_SOURCE_DIR}/main_numworks.c"
        ${common_sources})
    target_include_directories(numworks_frontend PRIVATE
        "${PROJECT_SOURCE_DIR}/platform/common" "${PROJECT_SOURCE_DIR}/platform/numworks")
    target_link_libraries(numworks_frontend PUBLIC tinyengine_game tinyengine_core)
    add_dependencies(numworks_frontend tinyengine_assets_${E_GAME_DATASET})
    target_compile_definitions(numworks_frontend PRIVATE "E_GAME_NAME=\"${E_GAME_NAME}\"")
    e_setup_device_target(numworks_frontend)

    set(icon_png "${PROJECT_SOURCE_DIR}/platform/numworks/icon.png")
    set(icon_object "${PROJECT_BINARY_DIR}/icon.o")
    add_custom_command(OUTPUT "${icon_object}"
        COMMAND ${E_NWLINK_COMMAND} png-icon-o "${icon_png}" "${icon_object}"
        DEPENDS "${icon_png}"
        COMMENT "Converting the app icon"
        VERBATIM)
    add_custom_target(numworks_icon DEPENDS "${icon_object}")

    # The relocatable app that is installed on the calculator. The icon object
    # carries no ARM EABI version: the linker takes the output's from its first
    # input, so the icon is linked after the compiled objects, as a library.
    e_add_calculator_program(numworks_nwa numworks_frontend)
    # The calculator's storage: on the device only (the emulator has none).
    target_sources(numworks_nwa PRIVATE
        "${PROJECT_SOURCE_DIR}/platform/numworks/storage/nw_storage.c")
    target_include_directories(numworks_nwa PRIVATE "${PROJECT_SOURCE_DIR}/platform/numworks")
    set_target_properties(numworks_nwa PROPERTIES OUTPUT_NAME "${E_GAME_NAME}" SUFFIX ".nwa"
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}" LINK_DEPENDS "${icon_object}")
    target_link_libraries(numworks_nwa PRIVATE "${icon_object}")
    add_dependencies(numworks_nwa numworks_icon)
    if(E_NUMWORKS_GC)
        target_link_options(numworks_nwa PRIVATE -Wl,-e,main -Wl,-u,eadk_app_name
            -Wl,-u,eadk_app_icon -Wl,-u,eadk_api_level -Wl,--gc-sections)
    endif()
    if(E_NUMWORKS_LTO)
        target_link_options(numworks_nwa PRIVATE -flinker-output=nolto-rel)
    endif()
    target_link_options(numworks_nwa PRIVATE ${E_EADK_LDFLAGS})
    # The 64-bit division helper of libgcc (__udivmoddi4) brings an .ARM.exidx
    # unwind section. nwlink's linker script does not place it, so it lands after
    # _eadk_app_end and the app header's end no longer matches the end of the
    # image. Nothing unwinds in a C app: strip it from the .nwa.
    add_custom_command(TARGET numworks_nwa POST_BUILD
        COMMAND "${E_ARM_OBJCOPY}" -R ".ARM.exidx*" -R ".ARM.extab*" -R ".rel.ARM.exidx*"
                "$<TARGET_FILE:numworks_nwa>"
        VERBATIM)

    # nwlink relinks the app against the RAM range: into the .bin, then the ELF.
    foreach(format IN ITEMS bin elf)
        set(output "${PROJECT_BINARY_DIR}/${E_GAME_NAME}.${format}")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${output}"
            COMMAND ${E_NWLINK_COMMAND} nwa-${format}
                    --ram-start ${E_NUMWORKS_RAM_START} --ram-length ${E_NUMWORKS_RAM_LENGTH}
                    "$<TARGET_FILE:numworks_nwa>" "${output}"
            DEPENDS numworks_nwa
            COMMENT "Linking ${E_GAME_NAME}.${format} against ${E_NUMWORKS_RAM_LENGTH} B of RAM"
            VERBATIM)
    endforeach()
    add_custom_target(numworks ALL DEPENDS "${PROJECT_BINARY_DIR}/${E_GAME_NAME}.bin")
    add_custom_target(numworks_elf DEPENDS "${PROJECT_BINARY_DIR}/${E_GAME_NAME}.elf")

    # .heap is what is left free up to E_NUMWORKS_RAM_LENGTH.
    add_custom_target(numworks_size
        COMMAND "${CMAKE_COMMAND}" "-DSIZE=${E_ARM_SIZE}"
                "-DELF=${PROJECT_BINARY_DIR}/${E_GAME_NAME}.elf"
                -P "${PROJECT_SOURCE_DIR}/cmake/scripts/numworks_size.cmake"
        USES_TERMINAL VERBATIM)
    add_dependencies(numworks_size numworks_elf)

    add_custom_target(numworks_install
        COMMAND ${E_NWLINK_COMMAND} install-nwa "$<TARGET_FILE:numworks_nwa>"
        COMMENT "Installing on the calculator over USB"
        USES_TERMINAL VERBATIM)
    add_dependencies(numworks_install numworks_nwa)
endfunction()
