include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RetroFrontend.cmake")

function(cx_native_frontends name system platform architectures)
    if(NOT DEFINED XXEMUL_PLATFORMS)
        set(XXEMUL_PLATFORMS "${platform}")
    endif()
    if(NOT DEFINED XXEMUL_ARCHITECTURES)
        set(XXEMUL_ARCHITECTURES "${architectures}")
    endif()

    cx_retro_frontends(${name} "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/sharedemulator/native_guest.c")
    string(TOUPPER "${system}" system_macro)
    target_compile_definitions(${name}_guest PUBLIC CX_RETRO_NATIVE=1 CX_NATIVE_${system_macro}=1)
    if(BUILD_TESTING AND TARGET "${name}" AND system MATCHES "^(freebsd|netbsd|openbsd)$" AND
       (XXEMUL_ARCHITECTURES STREQUAL "all" OR XXEMUL_ARCHITECTURES MATCHES "(^|[,;])x86($|[,;])"))
        find_program(CX_BSD_ZIG NAMES zig)
        if(CX_BSD_ZIG)
            cx_bsd_guest_test(${name} ${system} devices)
            cx_bsd_guest_test(${name} ${system} modes)
            cx_bsd_guest_test(${name} ${system} links)
        endif()
    endif()
endfunction()

# Zig supplies the BSD syscall headers and the cross linker. Static guests
# carry the appropriate ELF note or ABI byte and need no system root tree.
function(cx_bsd_guest_test name system suite)
    set(test "${name}.${suite}")
    set(guest "${CMAKE_CURRENT_BINARY_DIR}/${test}")
    set(linker_target elf_x86_64)
    if(system STREQUAL "freebsd")
        set(linker_target elf_x86_64_fbsd)
    endif()
    file(MAKE_DIRECTORY "${guest}.work")
    add_test(NAME "${test}.compile" COMMAND "${CX_BSD_ZIG}" cc
        -target "x86_64-${system}" -ffreestanding -fno-stack-protector -fno-pie -O1 -c
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tests/bsd_${suite}.c" -o "${guest}.o")
    set_tests_properties("${test}.compile" PROPERTIES FIXTURES_SETUP "${test}.object")
    add_test(NAME "${test}.link" COMMAND "${CX_BSD_ZIG}" ld.lld
        -m "${linker_target}" -static -e _start -o "${guest}.elf" "${guest}.o")
    set_tests_properties("${test}.link" PROPERTIES FIXTURES_REQUIRED "${test}.object" FIXTURES_SETUP "${test}.image")
    add_test(NAME "${test}" COMMAND "${name}" --workdir "${guest}.work" --max-steps 1000000 "${guest}.elf")
    set_tests_properties("${test}" PROPERTIES FIXTURES_REQUIRED "${test}.image" TIMEOUT 30)
endfunction()
