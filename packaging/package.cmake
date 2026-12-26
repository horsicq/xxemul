cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED CX_PACKAGE_SOURCE)
    message(FATAL_ERROR "Specify the emulator source directory with CX_PACKAGE_SOURCE")
endif()
get_filename_component(source "${CX_PACKAGE_SOURCE}" REALPATH)
get_filename_component(project "${source}" NAME)

set(CX_PACKAGE_BUILD_DIR "${source}/build/packaging" CACHE PATH "Packaging build directory")
set(CX_PACKAGE_OUTPUT_DIR "${source}/release" CACHE PATH "Package output directory")
file(MAKE_DIRECTORY "${CX_PACKAGE_OUTPUT_DIR}")
get_filename_component(output "${CX_PACKAGE_OUTPUT_DIR}" REALPATH)

execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${CX_PACKAGE_BUILD_DIR}"
            -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release ${CX_PACKAGE_CONFIGURE_ARGS}
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${CX_PACKAGE_BUILD_DIR}" --config Release
    COMMAND_ERROR_IS_FATAL ANY)

string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 nonce)
set(staging "${output}/.package-${nonce}")
file(MAKE_DIRECTORY "${staging}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${CX_PACKAGE_BUILD_DIR}" --config Release
            --prefix "${staging}/${project}"
    COMMAND_ERROR_IS_FATAL ANY)
file(INSTALL "${source}/README.md" DESTINATION "${staging}/${project}")

if(CMAKE_HOST_WIN32)
    set(archive "${project}-windows.zip")
    set(archive_args cf --format=zip)
else()
    set(archive "${project}-linux.tar.gz")
    set(archive_args czf)
endif()
list(POP_FRONT archive_args archive_command)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E tar "${archive_command}" "${staging}/${archive}" ${archive_args} "${project}"
    WORKING_DIRECTORY "${staging}"
    COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${staging}/${archive}" "${output}/${archive}")
file(REMOVE_RECURSE "${staging}")
message(STATUS "Package: ${output}/${archive}")
