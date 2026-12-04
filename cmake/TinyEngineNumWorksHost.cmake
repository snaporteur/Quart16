# TinyEngineNumWorksHost.cmake - the NumWorks front-end on this computer
# (E_TARGET=numworks without a cross toolchain, preset numworks-host).
#
# main_numworks.c, the engine and the game are built with the host compiler
# against platform/numworks/sim (EADK on raylib), with E_TARGET_NUMWORKS (same
# heap size and limits as the device) and UBSan. It checks the code, not its
# speed. The unit tests of this build run with the same settings.
#
# Targets:
#   numworks_host        tinyengine_sim (needs raylib)
#   numworks_host_run    runs it in a window
#   numworks_host_shots  scripted headless run: PNGs in shots/
#
# Option:
#   E_UBSAN   stop on any undefined behaviour (default ON)

include_guard(GLOBAL)
include(TinyEngineNumWorksRuns)

macro(e_platform_settings)
    option(E_UBSAN "Build the NumWorks host build with UBSan" ON)
    set(E_C_WARNINGS -Wall -Wextra)
    set(CMAKE_C_FLAGS_RELEASE "-O2")
    add_compile_options(-g)
    if(E_UBSAN)
        add_compile_options(-fsanitize=undefined -fno-sanitize-recover=undefined)
        add_link_options(-fsanitize=undefined)
    endif()
    e_use_relative_file_names()
endmacro()

macro(e_platform_targets)
    e_find_raylib(raylib_target)
    if(raylib_target)
        file(GLOB numworks_host_sources CONFIGURE_DEPENDS
            "${PROJECT_SOURCE_DIR}/platform/common/*.c"
            "${PROJECT_SOURCE_DIR}/platform/numworks/sim/*.c")
        add_executable(numworks_host "${PROJECT_SOURCE_DIR}/main_numworks.c"
            ${numworks_host_sources})
        set_target_properties(numworks_host PROPERTIES OUTPUT_NAME tinyengine_sim)
        target_compile_definitions(numworks_host PRIVATE "E_GAME_NAME=\"${E_GAME_NAME}\"")
        target_include_directories(numworks_host PRIVATE
            "${PROJECT_SOURCE_DIR}/platform/common"
            "${PROJECT_SOURCE_DIR}/platform/numworks"
            "${PROJECT_SOURCE_DIR}/platform/numworks/sim")
        target_link_libraries(numworks_host PRIVATE tinyengine_game tinyengine_core
            ${raylib_target} m)
        add_dependencies(numworks_host tinyengine_assets_${E_GAME_DATASET})
        e_setup_target(numworks_host)
        e_add_numworks_runs(numworks_host
            SHOT_ENVIRONMENT "EADK_SIM_DT_MS=${E_SIM_DT_MS}"
            COMMAND "$<TARGET_FILE:numworks_host>")
    else()
        message(WARNING "raylib not found: the NumWorks host build is not built "
                        "(install raylib, e.g. `brew install raylib`)")
    endif()
endmacro()
