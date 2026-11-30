# TinyEngineAssets.cmake - compiling asset projects into C with the asset compiler.
#
# The compiler itself is built by workflow/CMakeLists.txt (target
# tinyengine_compiler, executable E_ASSET_COMPILER). It runs on the build
# machine, in native and cross builds alike.
#
#   e_add_assets(<name> <project.json> [START <start>] [SCENES <a,b>])
#       Generates ${E_GENERATED_DIR}/<name>/data.c and data.h from an asset
#       project file; the files of its folder and subfolders are its inputs. START
#       and SCENES replace the start and the scenes of the project (the options
#       --start and --scenes of the compiler). Defines the target tinyengine_assets_<name> and appends the
#       output directory to the global property E_DATASET_DIRS.
#       A target that compiles or includes the files must call
#       add_dependencies(<target> tinyengine_assets_<name>), and must be defined
#       in another directory than the caller of e_add_assets: otherwise the
#       Makefile generators run the compiler once per target, in parallel.
#
#   e_add_asset_report(<target> <project.json>)
#       A target, built on request only, that prints the compiler's budget report.
#
#   e_tracked_files(<out_var> <manifest> <title> <glob>...)
#       The files matching the recursive globs (hidden files excluded), for the
#       DEPENDS of a custom command. A file added or removed re-runs CMake
#       (CONFIGURE_DEPENDS) and rewrites <manifest>; depend on the manifest too,
#       because neither make nor ninja notices that an input disappeared, or an
#       added file older than the output. <title> is written at its top, so a
#       change of title re-runs the command as well.

include_guard(GLOBAL)

function(e_tracked_files out_var manifest title)
    file(GLOB_RECURSE files CONFIGURE_DEPENDS LIST_DIRECTORIES false ${ARGN})
    list(FILTER files EXCLUDE REGEX "/\\.[^/]*$")
    list(SORT files)
    string(REPLACE ";" "\n" listing "${files}")
    # Written only when the content changes.
    file(CONFIGURE OUTPUT "${manifest}" CONTENT "${title}\n${listing}\n" @ONLY)
    set(${out_var} "${files}" PARENT_SCOPE)
endfunction()

# <project.json> -> its absolute path and its directory.
function(e_asset_project project out_file out_dir)
    get_filename_component(file "${project}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
    if(NOT EXISTS "${file}" OR IS_DIRECTORY "${file}")
        message(FATAL_ERROR "asset project file not found: ${file}")
    endif()
    get_filename_component(dir "${file}" DIRECTORY)
    set(${out_file} "${file}" PARENT_SCOPE)
    set(${out_dir} "${dir}" PARENT_SCOPE)
endfunction()

function(e_add_assets name project)
    # Either may be empty, which cmake_parse_arguments warns about.
    set(arg_START "")
    set(arg_SCENES "")
    set(keyword "")
    foreach(a IN LISTS ARGN)
        if(a MATCHES "^(START|SCENES)$")
            set(keyword "${a}")
        else()
            set(arg_${keyword} "${a}")
        endif()
    endforeach()
    set(options)
    if(arg_START)
        list(APPEND options --start "${arg_START}")
    endif()
    if(arg_SCENES)
        list(APPEND options --scenes "${arg_SCENES}")
    endif()
    e_asset_project("${project}" project_file assets_dir)
    set(out_dir "${E_GENERATED_DIR}/${name}")
    set(outputs "${out_dir}/data.c" "${out_dir}/data.h")
    set(manifest "${E_GENERATED_DIR}/${name}.manifest")
    e_tracked_files(inputs "${manifest}" "project: ${project_file} ${options}" "${assets_dir}/*")

    add_custom_command(
        OUTPUT ${outputs}
        COMMAND "${E_ASSET_COMPILER}" "${assets_dir}" ${options} -o "${out_dir}"
        DEPENDS "${E_ASSET_COMPILER}" tinyengine_compiler "${manifest}" ${inputs}
        COMMENT "Compiling the '${name}' assets (${project_file} ${options})"
        VERBATIM)
    add_custom_target(tinyengine_assets_${name} DEPENDS ${outputs})
    add_dependencies(tinyengine_assets_${name} tinyengine_compiler)
    set_property(GLOBAL APPEND PROPERTY E_DATASET_DIRS "${out_dir}")
endfunction()

function(e_add_asset_report target project)
    e_asset_project("${project}" project_file assets_dir)
    # The compiler always writes its outputs: they go to a scratch directory, so
    # the report never races with, or touches, the files being compiled.
    add_custom_target(${target}
        COMMAND "${E_ASSET_COMPILER}" "${assets_dir}" -o "${E_GENERATED_DIR}/${target}" --report
        COMMENT "Asset report of ${project_file}"
        USES_TERMINAL VERBATIM)
    add_dependencies(${target} tinyengine_compiler)
endfunction()
