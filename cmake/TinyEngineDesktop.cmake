# TinyEngineDesktop.cmake - the desktop application (main.c, raylib), for
# development and tests.
#
# Target:
#   tinyengine   build/<preset>/<name> (E_GAME_NAME) [--frames N] [--screenshot out.png]
#                not declared (with a warning) when raylib is not installed

include_guard(GLOBAL)

macro(e_platform_settings)
    # -O2 rather than CMake's default -O3: closer to what the device builds use.
    set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
endmacro()

macro(e_platform_targets)
    e_find_raylib(raylib_target)
    if(raylib_target)
        add_executable(tinyengine "${PROJECT_SOURCE_DIR}/main.c")
        target_link_libraries(tinyengine PRIVATE tinyengine_game tinyengine_core
            ${raylib_target})
        add_dependencies(tinyengine tinyengine_assets_${E_GAME_DATASET})
        set_target_properties(tinyengine PROPERTIES OUTPUT_NAME "${E_GAME_NAME}")
        target_compile_definitions(tinyengine PRIVATE "E_GAME_NAME=\"${E_GAME_NAME}\"")
        e_setup_target(tinyengine)
    else()
        message(WARNING "raylib not found: the desktop executable is not built "
                        "(install raylib, e.g. `brew install raylib`)")
    endif()
endmacro()
