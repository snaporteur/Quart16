# Toolchain file of the NumWorks N0120 (Cortex-M7), for arm-none-eabi-gcc with
# newlib (--specs=nano.specs). The device flags come from nwlink and are added by
# cmake/TinyEngineNumWorks.cmake.
#
#   cmake --preset numworks
#   cmake -B build-numworks -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/numworks.cmake

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-m7)
# Tells the root CMakeLists.txt which platform this toolchain builds.
set(E_NUMWORKS_TOOLCHAIN TRUE)

find_program(E_ARM_GCC arm-none-eabi-gcc DOC "ARM cross compiler")
if(NOT E_ARM_GCC)
    message(FATAL_ERROR "arm-none-eabi-gcc not found: install it "
        "(brew install numworks/tap/arm-none-eabi-gcc) or set E_ARM_GCC.")
endif()
set(CMAKE_C_COMPILER "${E_ARM_GCC}")

# The binutils next to the compiler; gcc-ar and gcc-ranlib also handle LTO.
get_filename_component(arm_bin "${E_ARM_GCC}" DIRECTORY)
find_program(E_ARM_AR arm-none-eabi-gcc-ar HINTS "${arm_bin}")
find_program(E_ARM_RANLIB arm-none-eabi-gcc-ranlib HINTS "${arm_bin}")
find_program(E_ARM_SIZE arm-none-eabi-size HINTS "${arm_bin}")
find_program(E_ARM_OBJCOPY arm-none-eabi-objcopy HINTS "${arm_bin}")
set(CMAKE_AR "${E_ARM_AR}" CACHE FILEPATH "Archiver")
set(CMAKE_RANLIB "${E_ARM_RANLIB}" CACHE FILEPATH "Archive indexer")

# A bare-metal program cannot be linked without the app's flags.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
