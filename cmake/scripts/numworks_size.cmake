# Prints the sections of the NumWorks app that matter (target numworks_size):
#     cmake -DSIZE=<arm-none-eabi-size> -DELF=<tinyengine.elf> -P numworks_size.cmake

execute_process(COMMAND "${SIZE}" -A "${ELF}"
    OUTPUT_VARIABLE report RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "${SIZE} -A ${ELF} failed (${result})")
endif()
string(REPLACE "\n" ";" lines "${report}")
foreach(line IN LISTS lines)
    if(line MATCHES "^(section|\\.text|\\.rodata|\\.data|\\.bss|\\.heap)")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${line}")
    endif()
endforeach()
