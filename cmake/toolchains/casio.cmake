# Toolchain file of the Casio Graph 90+E / fx-CG50, for the casio presets: it
# locates the fxSDK and hands over to its fx-CG toolchain file, with the same
# variables as `fxsdk build-cg` (which does not use this file).
#
# The fxsdk command is searched in the PATH, then in ~/.local/bin. The build
# itself runs the fxSDK tools by name (fxgxa), so its directory must be in the
# PATH while building: the casio presets add ~/.local/bin.

find_program(E_FXSDK fxsdk HINTS "$ENV{HOME}/.local/bin" DOC "The fxSDK command")
if(NOT E_FXSDK)
    message(FATAL_ERROR "fxsdk not found: install the fxSDK (platform/casio/README.md), "
        "put it in the PATH or set E_FXSDK.")
endif()
get_filename_component(fxsdk_bin "${E_FXSDK}" DIRECTORY)
get_filename_component(fxsdk_prefix "${fxsdk_bin}" DIRECTORY)

# For the configuration: the fxSDK modules run fxsdk and sh-elf-gcc by name.
if(NOT ":$ENV{PATH}:" MATCHES ":${fxsdk_bin}:")
    set(ENV{PATH} "${fxsdk_bin}:$ENV{PATH}")
endif()

set(fxsdk_modules "${fxsdk_prefix}/lib/cmake/fxsdk")
if(NOT EXISTS "${fxsdk_modules}/FXCG50.cmake")
    message(FATAL_ERROR "no fx-CG toolchain file in ${fxsdk_modules}")
endif()
list(APPEND CMAKE_MODULE_PATH "${fxsdk_modules}")
set(FXSDK_CMAKE_MODULE_PATH "${fxsdk_modules}")
include("${fxsdk_modules}/FXCG50.cmake")
