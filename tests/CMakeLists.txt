# Host unit tests and benchmarks. Their executables go to the top of the build
# directory (build/test_math, build/bench_city).
#
#   test_*           one executable per test_*.c, registered in CTest
#   no_float_in_src  CTest check that device code has no floating point
#   bench_city       whole city frames: time, pipeline counters, frame hashes
#   bench_city_prof  the same with the raster counters (built on request only)
#   bench_raster     the rasterizer alone, in ns per pixel
# The benchmarks are not CTest tests; their figures mean something in Release.
#
# The game and its data are not linked into the tests: a test includes the data
# it runs on, "city/data.c", "small/data.c", "bends/data.c", "flow/data.c" or "features/data.c" (in
# E_GENERATED_DIR), then game_unity.h when it runs the real game. The data.h of
# the included data wins; city/ on the include path only lets the game's
# #include "data.h" resolve.

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

function(e_add_host_program target source core)
    add_executable(${target} "${source}")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
        "${E_GENERATED_DIR}" "${E_GENERATED_DIR}/city")
    target_link_libraries(${target} PRIVATE ${core})
    if(NOT WIN32)
        target_link_libraries(${target} PRIVATE m)
    endif()
    # glibc hides clock_gettime under -std=c99 unless POSIX is requested.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(${target} PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
    add_dependencies(${target} tinyengine_assets_city tinyengine_assets_small
        tinyengine_assets_bends tinyengine_assets_flow tinyengine_assets_features)
    e_setup_target(${target})
endfunction()

file(GLOB test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*.c")
foreach(source IN LISTS test_sources)
    get_filename_component(name "${source}" NAME_WE)
    e_add_host_program(${name} "${source}" tinyengine_core_dbg)
    add_test(NAME ${name} COMMAND ${name})
endforeach()

# Disabled while the owner aligns the heat values of the police (g_police.c);
# still built. Remove this line once test_police.c expects the new values.
set_tests_properties(test_police PROPERTIES DISABLED TRUE)

e_add_host_program(bench_city bench_city.c tinyengine_core)
e_add_host_program(bench_city_prof bench_city.c tinyengine_core_prof)
set_target_properties(bench_city_prof PROPERTIES EXCLUDE_FROM_ALL ON)
e_add_host_program(bench_raster bench_raster.c tinyengine_core)

get_property(dataset_dirs GLOBAL PROPERTY E_DATASET_DIRS)
string(REPLACE ";" "|" dataset_dirs "${dataset_dirs}")
add_test(NAME no_float_in_src
    COMMAND ${CMAKE_COMMAND} "-DROOT=${PROJECT_SOURCE_DIR}" "-DDATA_DIRS=${dataset_dirs}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_no_float.cmake")
add_test(NAME logic_knows_no_gameplay
    COMMAND ${CMAKE_COMMAND} "-DROOT=${PROJECT_SOURCE_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_logic_layer.cmake")
