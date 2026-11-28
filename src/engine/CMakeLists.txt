# The engine. Every .c below this directory is globbed, so new files and new
# subfolders need no CMake change; every directory holding a header is on the
# include path (includes are flat, so header names are unique).
#
# Targets (static libraries, same sources, usable with a cross toolchain):
#   tinyengine_core       the engine; E_DEBUG in Debug builds
#   tinyengine_core_dbg   always built with E_DEBUG, for the tests
#   tinyengine_core_prof  with E_PROFILE_RASTER, for bench_city_prof (built on
#                         request only)

file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
e_header_directories(include_directories ${headers})

function(e_add_core target)
    add_library(${target} STATIC ${sources} ${headers})
    target_include_directories(${target} PUBLIC ${include_directories})
    target_compile_definitions(${target} PUBLIC E_TARGET_${E_TARGET_UPPER}=1)
    e_setup_device_target(${target})
endfunction()

e_add_core(tinyengine_core)
target_compile_definitions(tinyengine_core PUBLIC $<$<CONFIG:Debug>:E_DEBUG=1>)

if(E_BUILD_TESTS)
    e_add_core(tinyengine_core_dbg)
    target_compile_definitions(tinyengine_core_dbg PUBLIC E_DEBUG=1)

    e_add_core(tinyengine_core_prof)
    target_compile_definitions(tinyengine_core_prof PUBLIC E_PROFILE_RASTER=1)
    set_target_properties(tinyengine_core_prof PROPERTIES EXCLUDE_FROM_ALL ON)
endif()
