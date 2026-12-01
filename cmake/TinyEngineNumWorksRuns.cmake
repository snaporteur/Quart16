# TinyEngineNumWorksRuns.cmake - the window run and the scripted run shared by
# the N0120 emulator and the NumWorks host build.
#
#   e_add_numworks_runs(<target> [SHOT_ENVIRONMENT <VAR=value>...]
#                       COMMAND <program> [<args>...])
#       <target>_run    runs the command in a window
#       <target>_shots  runs the script below: a report, and PNG screenshots in
#                       <build>/shots/
#       <target> must exist and build what the command needs.
#
# The script (cache variables, see platform/numworks/sim/eadk_sim.c for the
# EADK_SIM_* variables they become): stand still, walk, turn left while walking,
# walk, run (OK), orbit the camera (var).
#   E_SIM_FRAMES   frames before the app quits
#   E_SIM_INPUT    "count:keys;count:keys;..."
#   E_SIM_SHOT_AT  frames to save
#   E_SIM_DT_MS    virtual clock of the host build, ms per frame (the emulator
#                  uses the emulated calculator's clock)

include_guard(GLOBAL)

set(E_SIM_FRAMES "240" CACHE STRING "Frames of the scripted NumWorks run")
set(E_SIM_INPUT "2:none;1:ok;3:none;1:toolbox;19:none;60:up;25:up+left;45:up;30:up+ok;3:none;1:toolbox;20:none;1:down;2:none;1:ok;15:none;12:var" CACHE STRING
    "Keys of the scripted NumWorks run")
set(E_SIM_SHOT_AT "2,20,86,110,155,185,205,220,240" CACHE STRING
    "Frames saved by the scripted NumWorks run")
set(E_SIM_DT_MS "33" CACHE STRING "Virtual clock of the scripted host run, ms per frame")

function(e_add_numworks_runs target)
    cmake_parse_arguments(RUN "" "" "SHOT_ENVIRONMENT;COMMAND" ${ARGN})

    add_custom_target(${target}_run
        COMMAND ${RUN_COMMAND}
        USES_TERMINAL VERBATIM)
    add_dependencies(${target}_run ${target})

    # The input script holds semicolons, CMake's list separator.
    string(REPLACE ";" "$<SEMICOLON>" input "${E_SIM_INPUT}")
    set(shots "${PROJECT_BINARY_DIR}/shots")
    add_custom_target(${target}_shots
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shots}"
        COMMAND "${CMAKE_COMMAND}" -E env
                "EADK_SIM_FRAMES=${E_SIM_FRAMES}"
                "EADK_SIM_INPUT=${input}"
                "EADK_SIM_SHOT_AT=${E_SIM_SHOT_AT}"
                ${RUN_SHOT_ENVIRONMENT}
                "EADK_SIM_SHOT=${shots}/frame"
                ${RUN_COMMAND}
        USES_TERMINAL VERBATIM)
    add_dependencies(${target}_shots ${target})
endfunction()
