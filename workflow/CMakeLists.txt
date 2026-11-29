# The host tools, built with cargo. They run on the build machine: a cross build
# builds them for the host too, never with the toolchain's compiler.
#
# Defines the target tinyengine_compiler, which produces E_ASSET_COMPILER (a copy
# of the compiler in this build directory). cargo only runs when a source file of
# the compiler is newer than that copy.
#
# Cache variables:
#   E_CARGO             the cargo executable (found in PATH, then ~/.cargo/bin)
#   E_CARGO_TARGET_DIR  cargo's target directory, shared by every build directory
#                       (default: $CARGO_TARGET_DIR, else workflow/target)
#   E_CARGO_FLAGS       extra `cargo build` arguments (default --locked; e.g.
#                       "--locked --offline")

# NO_CMAKE_FIND_ROOT_PATH: a cross toolchain file must not hide the host's cargo.
find_program(E_CARGO cargo
    PATHS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin"
    NO_CMAKE_FIND_ROOT_PATH
    DOC "cargo, to build the asset compiler")
if(NOT E_CARGO OR NOT EXISTS "${E_CARGO}")
    message(FATAL_ERROR
        "cargo not found (E_CARGO = ${E_CARGO}).\n"
        "tinyengine compiles its assets with a Rust program (workflow/compiler): "
        "install the Rust toolchain (https://rustup.rs), put cargo in the PATH, "
        "or configure with -DE_CARGO=/path/to/cargo.")
endif()

if(DEFINED ENV{CARGO_TARGET_DIR})
    set(default_target_dir "$ENV{CARGO_TARGET_DIR}")
else()
    set(default_target_dir "${CMAKE_CURRENT_SOURCE_DIR}/target")
endif()
set(E_CARGO_TARGET_DIR "${default_target_dir}" CACHE STRING
    "cargo target directory (relative paths: from the repository root)")
set(E_CARGO_FLAGS "--locked" CACHE STRING "Extra arguments of cargo build")
separate_arguments(cargo_flags UNIX_COMMAND "${E_CARGO_FLAGS}")
get_filename_component(target_dir "${E_CARGO_TARGET_DIR}" ABSOLUTE
    BASE_DIR "${PROJECT_SOURCE_DIR}")

if(CMAKE_HOST_WIN32)
    set(exe_suffix ".exe")
else()
    set(exe_suffix "")
endif()
set(built "${target_dir}/release/tinyengine-compiler${exe_suffix}")
set(compiler "${CMAKE_CURRENT_BINARY_DIR}/tinyengine-compiler${exe_suffix}")
set(E_ASSET_COMPILER "${compiler}" CACHE INTERNAL "The asset compiler executable")

# The inputs of cargo: the manifest, sources and build script of every crate of
# the workspace (its folders holding a Cargo.toml), so a new crate or file needs
# no change here.
file(GLOB crate_manifests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*/Cargo.toml")
set(source_globs)
foreach(crate_manifest IN LISTS crate_manifests)
    get_filename_component(crate "${crate_manifest}" DIRECTORY)
    list(APPEND source_globs "${crate}/src/*")
    if(EXISTS "${crate}/build.rs")
        list(APPEND crate_manifests "${crate}/build.rs")
    endif()
endforeach()
set(manifest "${CMAKE_CURRENT_BINARY_DIR}/tinyengine-compiler.manifest")
e_tracked_files(sources "${manifest}" "target dir: ${target_dir}\nflags: ${E_CARGO_FLAGS}"
    ${source_globs})

# The cross build's environment stays out of cargo, and so does make's job
# server, which cargo cannot join from here. The copy is removed first because
# macOS kills an executable overwritten in place, and touched because copying
# may keep the original date.
add_custom_command(
    OUTPUT "${compiler}"
    COMMAND "${CMAKE_COMMAND}" -E env
            --unset=CC --unset=CXX --unset=AR --unset=CFLAGS --unset=CXXFLAGS
            --unset=LDFLAGS --unset=CARGO_BUILD_TARGET --unset=MAKEFLAGS --unset=MFLAGS
            "${E_CARGO}" build --release --package tinyengine-compiler
            --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml"
            --target-dir "${target_dir}" ${cargo_flags}
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${compiler}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${built}" "${compiler}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${compiler}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.lock"
            ${crate_manifests}
            "${manifest}" ${sources}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Building the asset compiler (cargo)"
    USES_TERMINAL VERBATIM)
add_custom_target(tinyengine_compiler DEPENDS "${compiler}")
