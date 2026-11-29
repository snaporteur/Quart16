# The demo game and its data. Every .c below this directory is globbed, so new
# modules need no CMake change (they are still listed in tests/game_unity.h).
#
# Target:
#   tinyengine_game   object library: the game and the data.c generated from
#                     E_GAME_PROJECT. Linking it gives the engine and the include
#                     path of data.h.
#
# An object library, so its objects are always linked: the engine calls
# g_init / g_update, and an archive could be skipped by an order-dependent
# linker before those references appear.

file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
e_header_directories(include_directories ${headers})

add_library(tinyengine_game OBJECT ${sources} ${headers} "${E_GAME_DATA_DIR}/data.c")
target_include_directories(tinyengine_game PUBLIC ${include_directories} "${E_GAME_DATA_DIR}")
target_link_libraries(tinyengine_game PUBLIC tinyengine_core)
add_dependencies(tinyengine_game tinyengine_assets_${E_GAME_DATASET})
e_setup_device_target(tinyengine_game)
