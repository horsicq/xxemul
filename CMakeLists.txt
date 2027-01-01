cmake_minimum_required(VERSION 3.20)

project(xxemul
    VERSION 0.1.0
    DESCRIPTION "C11 multi-architecture instruction emulator"
    LANGUAGES C
)

include(GNUInstallDirs)

# Tests and command-line applications are development support trees. Release
# exports may contain only the library headers and sources.
set(_xxemul_has_tests OFF)
if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    set(_xxemul_has_tests ON)
    include(CTest)
endif()

set(_xxemul_has_tools OFF)
if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    set(_xxemul_has_tools ON)
endif()

include(cmake/xxemul_profiles.cmake)

option(BUILD_SHARED_LIBS "Build xxemul as a shared library" OFF)
if(BUILD_SHARED_LIBS)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
if(_xxemul_has_tools)
    option(XXEMUL_BUILD_CLI "Build the flat-region command-line runner" ON)
    if(XXEMUL_ENABLE_MSDOS AND XXEMUL_ENABLE_X86)
        xxemul_auto_option(XXEMUL_BUILD_VIEWER "Build the DOS display viewer" ${_xxemul_full_profile})
    else()
        set(XXEMUL_BUILD_VIEWER OFF)
    endif()
else()
    set(XXEMUL_BUILD_CLI OFF)
    set(XXEMUL_BUILD_VIEWER OFF)
endif()
if(_xxemul_has_tests)
    option(XXEMUL_BUILD_TESTS "Build xxemul tests" ${PROJECT_IS_TOP_LEVEL})
else()
    set(XXEMUL_BUILD_TESTS OFF)
endif()
option(XXEMUL_USE_SYSTEM_CDISASM "Use an installed cdisasm package" OFF)
xxemul_auto_option(XXEMUL_ENABLE_DEX "Build the APK loader and Dalvik interpreter" ${_xxemul_full_profile})
option(XXEMUL_ENABLE_DOTNET "Build the managed PE loader and CIL interpreter" OFF)
option(XXEMUL_ENABLE_CPM "Build the CP/M 2.2 transient program runtime" OFF)
if(XXEMUL_ENABLE_CPM)
    if(NOT XXEMUL_ENABLE_Z80)
        message(FATAL_ERROR "XXEMUL_ENABLE_CPM requires the z80 architecture")
    endif()
    enable_language(CXX)
endif()
option(XXEMUL_CDISASM_EXTRA_OPCODES "Enable cdisasm's generated extra opcode catalog" ON)
set(XXEMUL_VIEWER_BACKEND "auto" CACHE STRING "Viewer backend: auto, win32, or sdl2")
set_property(CACHE XXEMUL_VIEWER_BACKEND PROPERTY STRINGS auto win32 sdl2)

set(XXEMUL_CDISASM_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../cdisasm"
    CACHE PATH "Path to the cdisasm source tree")
set(XXEMUL_XXFCLIB_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../xxfclib"
    CACHE PATH "Path to the xxfclib source tree")
set(XXEMUL_XXBYTE_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../xxbyte"
    CACHE PATH "Path to the xxbyte source tree")
set(XXEMUL_UPX_FIXTURE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/build-upx-fixtures"
    CACHE PATH "Optional UPX executable fixtures for integration tests")

set(_xxemul_disasm_components ${_xxemul_architectures} format)
if(XXEMUL_CDISASM_REQUIRE_X86)
    list(APPEND _xxemul_disasm_components x86)
    list(REMOVE_DUPLICATES _xxemul_disasm_components)
endif()
if(NOT TARGET cdisasm::cdisasm)
    if(XXEMUL_USE_SYSTEM_CDISASM)
        find_package(cdisasm CONFIG REQUIRED COMPONENTS ${_xxemul_disasm_components})
        set(XXEMUL_CDISASM_EXTRA_OPCODES ${cdisasm_USE_EXTRA_OPCODES})
    else()
        if(NOT EXISTS "${XXEMUL_CDISASM_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR "cdisasm was not found at ${XXEMUL_CDISASM_SOURCE_DIR}")
        endif()
        set(CDISASM_BUILD_SHARED_LIBS OFF)
        set(CDISASM_BUILD_EXAMPLES OFF)
        set(CDISASM_BUILD_FUZZERS OFF)
        set(CDISASM_BUILD_PACKAGE_TESTS OFF)
        set(CDISASM_VERIFY_GENERATED OFF)
        foreach(_family IN LISTS _xxemul_known_architectures)
            string(TOUPPER "${_family}" _upper)
            set(USE_ARCH_${_upper} ${XXEMUL_ENABLE_${_upper}})
        endforeach()
        if(XXEMUL_CDISASM_REQUIRE_X86)
            set(USE_ARCH_X86 ON)
        endif()
        set(USE_DISASM_FORMAT ON)
        set(USE_EXTRA_OPCODES ${XXEMUL_CDISASM_EXTRA_OPCODES})
        set(_xxemul_build_testing "${BUILD_TESTING}")
        set(BUILD_TESTING OFF)
        add_subdirectory(
            "${XXEMUL_CDISASM_SOURCE_DIR}"
            "${CMAKE_CURRENT_BINARY_DIR}/_deps/cdisasm"
            EXCLUDE_FROM_ALL)
        set(BUILD_TESTING "${_xxemul_build_testing}")
        unset(_xxemul_build_testing)
    endif()
endif()

foreach(_component IN LISTS _xxemul_disasm_components)
    if(NOT TARGET cdisasm::cdisasm_${_component})
        message(FATAL_ERROR "xxemul requires the cdisasm ${_component} component for this build")
    endif()
endforeach()

function(_xxemul_add_xxfclib)
    if(NOT EXISTS "${XXEMUL_XXFCLIB_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "xxfclib was not found at ${XXEMUL_XXFCLIB_SOURCE_DIR}")
    endif()
    set(XXFC_BUILD_TESTS OFF)
    set(XXFC_BUILD_SAMPLES OFF)
    if("windows" IN_LIST _xxemul_platforms OR "win16" IN_LIST _xxemul_platforms)
        # File-version APIs read PE resources without loading the target image.
        set(XXFC_ENABLE_STREAM_RESOURCES ON)
    endif()
    if(NOT DEFINED XXFC_BUILD_PROFILE)
        if(_xxemul_full_profile)
            set(XXFC_BUILD_PROFILE full)
        else()
            set(XXFC_BUILD_PROFILE native_emul)
        endif()
    endif()
    if(XXFC_BUILD_PROFILE STREQUAL "native_emul")
        set(XXFC_EMUL_READERS "${_xxemul_platforms}")
        set(XXFC_EMUL_DEX ${XXEMUL_ENABLE_DEX})
        set(XXFC_EMUL_DOTNET ${XXEMUL_ENABLE_DOTNET})
        set(BUILD_SHARED_LIBS OFF)
    endif()
    add_subdirectory("${XXEMUL_XXFCLIB_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/xxfclib" EXCLUDE_FROM_ALL)
endfunction()
if(NOT TARGET xxfclib::xxfclib)
    _xxemul_add_xxfclib()
endif()

function(_xxemul_add_xxbyte)
    if(NOT EXISTS "${XXEMUL_XXBYTE_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "xxbyte was not found at ${XXEMUL_XXBYTE_SOURCE_DIR}")
    endif()
    set(XXBYTE_BUILD_CLI OFF)
    set(XXBYTE_BUILD_TESTS OFF)
    set(XXBYTE_INSTALL OFF)
    if(NOT _xxemul_full_profile)
        set(BUILD_SHARED_LIBS OFF)
    endif()
    set(XXBYTE_FAMILIES "")
    if(XXEMUL_ENABLE_DEX)
        list(APPEND XXBYTE_FAMILIES DEX)
    endif()
    if(XXEMUL_ENABLE_DOTNET)
        list(APPEND XXBYTE_FAMILIES DOTNET)
    endif()
    add_subdirectory("${XXEMUL_XXBYTE_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/_deps/xxbyte" EXCLUDE_FROM_ALL)
endfunction()
if((XXEMUL_ENABLE_DEX OR XXEMUL_ENABLE_DOTNET) AND NOT TARGET xxbyte::xxbyte)
    _xxemul_add_xxbyte()
endif()

add_library(xxemul
    include/xxemul/xxemul.h
    include/xxemul/xxemul_file.h
    src/xxemul_internal.h
    src/xxemul.c
    src/xxemul_file.c
    src/xxemul_audio.c
    src/xxemul_opl.c
    src/xxemul_cpu.c
    src/xxemul_status.c
    src/xxemul_devices.c
    src/xxemul_display.c
    src/xxemul_net.c
    src/xxemul_image.c
    src/xxemul_unifont.c)
foreach(_arch IN LISTS _xxemul_architectures)
    target_sources(xxemul PRIVATE src/xxemul_${_arch}.c)
endforeach()
if(XXEMUL_ENABLE_Z80)
    target_sources(xxemul PRIVATE src/xxemul_z80_fast.c src/xxemul_z80_fast.h)
endif()
if(XXEMUL_ENABLE_M68K)
    target_sources(xxemul PRIVATE src/xxemul_m68k_fast.c src/xxemul_m68k_ops.h)
endif()
if(XXEMUL_ENABLE_IA64)
    target_sources(xxemul PRIVATE src/xxemul_ia64_memory.c)
endif()
if(XXEMUL_ENABLE_MIPS)
    target_sources(xxemul PRIVATE src/xxemul_mips64.c)
endif()
if(XXEMUL_ENABLE_MSDOS OR XXEMUL_ENABLE_AMIGAOS OR XXEMUL_ENABLE_ATARIST OR XXEMUL_ENABLE_OS2 OR XXEMUL_ENABLE_WIN16 OR XXEMUL_ENABLE_WINDOWS OR XXEMUL_ENABLE_ELF OR XXEMUL_ENABLE_DARWIN)
    target_sources(xxemul PRIVATE src/platforms/xxemul_host_path.c)
endif()
if(XXEMUL_ENABLE_MSDOS OR XXEMUL_ENABLE_ATARIST OR XXEMUL_ENABLE_WINDOWS OR XXEMUL_ENABLE_WIN16 OR XXEMUL_ENABLE_OS2 OR XXEMUL_ENABLE_CPM OR XXEMUL_ENABLE_ELF OR XXEMUL_ENABLE_DARWIN)
    target_sources(xxemul PRIVATE src/platforms/xxemul_fat.c src/platforms/xxemul_fat_io.c)
endif()
if(XXEMUL_ENABLE_MSDOS)
    target_sources(xxemul PRIVATE
        src/platforms/msdos/xxemul_com.c src/platforms/msdos/xxemul_msdos_exe.c
        src/platforms/msdos/xxemul_dos_loader.c src/platforms/msdos/xxemul_msdos.c
        src/platforms/msdos/xxemul_dos_files.c src/platforms/msdos/xxemul_dos_floppy.c src/platforms/msdos/xxemul_bios.c src/platforms/msdos/xxemul_dpmi.c
        src/platforms/msdos/xxemul_dos_devices.c)
endif()
if(XXEMUL_ENABLE_X86 OR XXEMUL_ENABLE_WINDOWS)
    target_sources(xxemul PRIVATE src/platforms/windows/xxemul_windows_context.c)
endif()
if(XXEMUL_ENABLE_WINDOWS)
    target_sources(xxemul PRIVATE
        src/platforms/windows/xxemul_pe.c src/platforms/windows/xxemul_windows.c
        src/platforms/windows/xxemul_windows_process_structures.c
        src/platforms/windows/xxemul_windows_unwind64.c src/platforms/windows/xxemul_windows_unwind_arm.c)
endif()
if(XXEMUL_ENABLE_ELF)
    target_sources(xxemul PRIVATE src/formats/xxemul_elf.c src/platforms/linux/xxemul_linux.c)
endif()
if(XXEMUL_ENABLE_DARWIN)
    target_sources(xxemul PRIVATE src/platforms/darwin/xxemul_macho.c
        src/platforms/darwin/xxemul_darwin.c src/platforms/darwin/xxemul_darwin_posix.c
        src/platforms/darwin/xxemul_darwin_archive.c src/platforms/darwin/xxemul_darwin_zlib.c src/platforms/darwin/xxemul_darwin_bzip2.c)
endif()
if(XXEMUL_ENABLE_ATARIST)
    target_sources(xxemul PRIVATE src/platforms/atarist/xxemul_atarist.c src/platforms/atarist/xxemul_atarist_hw.c
        src/platforms/atarist/xxemul_atarist_tos.c src/platforms/atarist/xxemul_atarist_gem.c src/platforms/atarist/xxemul_atarist_vdi.c
        src/platforms/atarist/xxemul_atarist_linea.c src/platforms/atarist/xxemul_atarist_aes.c src/platforms/atarist/xxemul_atarist_wind.c)
endif()
if(XXEMUL_ENABLE_AMIGAOS)
    target_sources(xxemul PRIVATE src/platforms/amigaos/xxemul_amigahunk.c src/platforms/amigaos/xxemul_amigaos.c)
endif()
if(XXEMUL_ENABLE_OS2)
    target_sources(xxemul PRIVATE src/platforms/os2/xxemul_os2_lx.c src/platforms/os2/xxemul_os2.c
        src/platforms/os2/xxemul_os2_country.c src/platforms/os2/xxemul_os2_suballoc.c
        src/platforms/os2/xxemul_os2_profile.c src/platforms/os2/xxemul_os2_module_file.c
        src/platforms/os2/xxemul_os2_resources.c)
endif()
if(XXEMUL_ENABLE_WIN16)
    target_sources(xxemul PRIVATE src/platforms/win16/xxemul_win16_ne.c
        src/platforms/win16/xxemul_win16.c src/platforms/win16/xxemul_win16_exec.c
        src/platforms/win16/xxemul_win16_library.c
        src/platforms/win16/xxemul_win16_menu.c
        src/platforms/win16/xxemul_win16_dde.c
        src/platforms/win16/xxemul_win16_progman.c
        src/platforms/win16/xxemul_win16_hooks.c
        src/platforms/win16/xxemul_win16_find.c src/platforms/win16/xxemul_win16_resources.c
        src/platforms/win16/xxemul_win16_dialogs.c src/platforms/win16/xxemul_win16_messages.c
        src/platforms/win16/xxemul_win16_timers.c
        src/platforms/win16/xxemul_win16_multimedia.c
        src/platforms/win16/xxemul_win16_wave.c
        src/platforms/win16/xxemul_win16_screen.c
        src/platforms/win16/xxemul_win16_gdi.c
        src/platforms/win16/xxemul_win16_format.c src/platforms/win16/xxemul_win16_profiles.c
        src/platforms/win16/xxemul_win16_version.c)
endif()
add_library(xxemul::xxemul ALIAS xxemul)
set_property(TARGET xxemul PROPERTY XXEMUL_ARCHITECTURES "${_xxemul_architectures}")
if(XXEMUL_ENABLE_WINDOWS AND XXEMUL_ENABLE_X86)
    set_property(TARGET xxemul PROPERTY XXEMUL_HAS_WINDOWS_BRIDGE ON)
endif()

if(XXEMUL_ENABLE_DEX)
    target_sources(xxemul PRIVATE
        include/xxemul/xxemul_dex.h
        include/xxemul/xxemul_dex_runtime.h
        src/xxemul_dex_internal.h
        src/formats/xxemul_dex.c
        src/formats/xxemul_apk.c
        src/xxemul_dex_runtime.c)
    target_link_libraries(xxemul PRIVATE xxbyte::xxbyte)
endif()

if(XXEMUL_ENABLE_DOTNET)
    target_sources(xxemul PRIVATE
        include/xxemul/xxemul_dotnet.h
        include/xxemul/xxemul_dotnet_runtime.h
        include/xxemul/xxemul_dotnet_bcl.h
        src/xxemul_dotnet_internal.h
        src/formats/xxemul_dotnet.c
        src/xxemul_dotnet_runtime.c
        src/xxemul_dotnet_bcl.c)
    target_link_libraries(xxemul PRIVATE xxbyte::xxbyte)
endif()

configure_file(cmake/xxemul_config.h.in generated/xxemul/xxemul_config.h @ONLY)
target_compile_features(xxemul PUBLIC c_std_11)
set_target_properties(xxemul PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_compile_definitions(xxemul PRIVATE XXEMUL_BUILDING_LIBRARY)
target_include_directories(xxemul
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xxemul
    PRIVATE
        cdisasm::cdisasm
        xxfclib::xxfclib
        ${CMAKE_DL_LIBS}
)
if(UNIX)
    # x87 instructions and FM sound use the math library in every configuration.
    target_link_libraries(xxemul PRIVATE m)
endif()

if(WIN32 AND XXEMUL_ENABLE_WINDOWS)
    target_link_libraries(xxemul PRIVATE advapi32 bcrypt ole32 oleaut32)
endif()

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(xxemul PUBLIC XXEMUL_STATIC)
endif()

if(MSVC)
    target_compile_options(xxemul PRIVATE /W4 /permissive-)
else()
    target_compile_options(xxemul PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(XXEMUL_ENABLE_CPM)
    add_library(xxemul_cpm STATIC
        include/xxemul/xxemul_cpm.h
        src/platforms/cpm/xxemul_cpm.cpp
        src/platforms/cpm/xxemul_cpm_internal.h)
    add_library(xxemul::cpm ALIAS xxemul_cpm)
    target_compile_features(xxemul_cpm PRIVATE cxx_std_17)
    target_link_libraries(xxemul_cpm PUBLIC xxemul::xxemul PRIVATE cdisasm::cdisasm xxfclib::xxfclib)
    if(MSVC)
        target_compile_options(xxemul_cpm PRIVATE /W4 /permissive-)
    else()
        target_compile_options(xxemul_cpm PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

if(XXEMUL_BUILD_CLI)
    add_executable(xxemul_cli tools/xxemul_cli.c)
    target_compile_features(xxemul_cli PRIVATE c_std_11)
    target_link_libraries(xxemul_cli PRIVATE xxemul::xxemul cdisasm::cdisasm)
endif()

if(XXEMUL_BUILD_VIEWER)
    string(TOLOWER "${XXEMUL_VIEWER_BACKEND}" _xxemul_viewer_backend)
    if(_xxemul_viewer_backend STREQUAL "auto")
        if(WIN32)
            set(_xxemul_viewer_backend "win32")
        else()
            set(_xxemul_viewer_backend "sdl2")
        endif()
    endif()
    if(_xxemul_viewer_backend STREQUAL "win32")
        if(NOT WIN32)
            message(FATAL_ERROR "The win32 viewer backend requires Windows")
        endif()
        set(_xxemul_viewer_source tools/xxemul_viewer.c)
    elseif(_xxemul_viewer_backend STREQUAL "sdl2")
        set(_xxemul_viewer_source tools/xxemul_viewer_sdl.c)
        find_package(SDL2 CONFIG QUIET)
        if(TARGET SDL2::SDL2)
            set(_xxemul_sdl_target SDL2::SDL2)
        else()
            find_package(PkgConfig QUIET)
            if(PkgConfig_FOUND)
                pkg_check_modules(XXEMUL_SDL2 QUIET IMPORTED_TARGET sdl2)
            endif()
            if(TARGET PkgConfig::XXEMUL_SDL2)
                set(_xxemul_sdl_target PkgConfig::XXEMUL_SDL2)
            else()
                message(FATAL_ERROR
                    "SDL2 development files are required for the viewer. "
                    "Install SDL2, or set -DXXEMUL_BUILD_VIEWER=OFF.")
            endif()
        endif()
    else()
        message(FATAL_ERROR
            "XXEMUL_VIEWER_BACKEND must be auto, win32, or sdl2")
    endif()
    add_executable(xxemul_viewer
        ${_xxemul_viewer_source}
        tools/xxemul_viewer_app.c
        tools/xxemul_viewer_app.h)
    target_compile_features(xxemul_viewer PRIVATE c_std_11)
    target_link_libraries(xxemul_viewer PRIVATE xxemul::xxemul)
    if(_xxemul_viewer_backend STREQUAL "win32")
        target_compile_definitions(xxemul_viewer PRIVATE WIN32_LEAN_AND_MEAN)
        target_link_libraries(xxemul_viewer PRIVATE user32 gdi32)
    else()
        target_link_libraries(xxemul_viewer PRIVATE ${_xxemul_sdl_target})
    endif()
endif()

if(XXEMUL_BUILD_TESTS AND BUILD_TESTING AND _xxemul_has_tests)
    add_executable(xxemul_host_path_tests
        tests/test_host_path.c
        src/platforms/xxemul_host_path.c)
    target_compile_features(xxemul_host_path_tests PRIVATE c_std_11)
    target_include_directories(xxemul_host_path_tests PRIVATE src)
    target_link_libraries(xxemul_host_path_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
    add_test(NAME xxemul_host_path_tests COMMAND xxemul_host_path_tests)
    if(XXEMUL_ENABLE_M68K AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_m68k_fast_tests tests/test_m68k_fast.c)
        target_include_directories(xxemul_m68k_fast_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(xxemul_m68k_fast_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_m68k_fast_tests COMMAND xxemul_m68k_fast_tests)
    endif()
    if(TARGET xxemul_cpm)
        add_executable(xxemul_cpm_machine_tests tests/test_cpm_machine.c)
        target_compile_features(xxemul_cpm_machine_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_cpm_machine_tests PRIVATE xxemul::cpm xxemul::xxemul)
        add_test(NAME xxemul_cpm_machine COMMAND xxemul_cpm_machine_tests)
    endif()
    if(XXEMUL_ENABLE_Z80 AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_z80_fast_tests tests/test_z80_fast.c)
        target_compile_features(xxemul_z80_fast_tests PRIVATE c_std_11)
        target_include_directories(xxemul_z80_fast_tests PRIVATE src)
        target_link_libraries(xxemul_z80_fast_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_z80_fast_tests COMMAND xxemul_z80_fast_tests)
    endif()
    if(XXEMUL_ENABLE_ARM AND XXEMUL_ENABLE_DARWIN AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_darwin_vm_tests tests/test_darwin_vm.c)
        target_compile_features(xxemul_darwin_vm_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_vm_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_vm_tests COMMAND xxemul_darwin_vm_tests)
        add_executable(xxemul_darwin_comm_tests tests/test_darwin_comm.c)
        target_compile_features(xxemul_darwin_comm_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_comm_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_comm_tests COMMAND xxemul_darwin_comm_tests)
        add_executable(xxemul_darwin_old_format_tests tests/test_darwin_old_format.c)
        target_compile_features(xxemul_darwin_old_format_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_old_format_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_old_format_tests COMMAND xxemul_darwin_old_format_tests)
    endif()
    if(XXEMUL_ENABLE_ARM AND XXEMUL_ENABLE_ELF)
        add_executable(xxemul_elf_arm_load_tests tests/test_elf_arm_load.c)
        target_link_libraries(xxemul_elf_arm_load_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_elf_arm_load_tests COMMAND xxemul_elf_arm_load_tests)
        if(NOT (WIN32 AND BUILD_SHARED_LIBS))
            add_executable(xxemul_arm_fast_blocks_tests tests/test_arm_fast_blocks.c)
            target_compile_features(xxemul_arm_fast_blocks_tests PRIVATE c_std_11)
            target_include_directories(xxemul_arm_fast_blocks_tests PRIVATE src)
            target_link_libraries(xxemul_arm_fast_blocks_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_arm_fast_blocks COMMAND xxemul_arm_fast_blocks_tests)
        endif()
    endif()
    if(XXEMUL_ENABLE_IA64)
        add_executable(xxemul_ia64_tests tests/test_ia64.c)
        target_link_libraries(xxemul_ia64_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_ia64_tests COMMAND xxemul_ia64_tests)
        add_executable(xxemul_ia64_memory_tests tests/test_ia64_memory.c)
        target_link_libraries(xxemul_ia64_memory_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_ia64_memory_tests COMMAND xxemul_ia64_memory_tests)
    endif()
    add_executable(xxemul_build_profile_tests tests/test_build_profile.c)
    target_link_libraries(xxemul_build_profile_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_build_profile_tests COMMAND xxemul_build_profile_tests)
    if(XXEMUL_ENABLE_X86)
        add_executable(xxemul_x86_segmented_tests tests/test_x86_segmented.c)
        target_link_libraries(xxemul_x86_segmented_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_segmented_non_dos COMMAND xxemul_x86_segmented_tests)
    endif()
    if(XXEMUL_ENABLE_X86 AND (XXEMUL_ENABLE_OS2 OR XXEMUL_ENABLE_DARWIN) AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_x86_native_fast_path_tests tests/test_x86_native_fast_path.c)
        target_compile_features(xxemul_x86_native_fast_path_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_x86_native_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_native_fast_path COMMAND xxemul_x86_native_fast_path_tests)
    endif()
    if(XXEMUL_ENABLE_X86 AND XXEMUL_ENABLE_WINDOWS AND XXEMUL_CDISASM_EXTRA_OPCODES AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_x86_mmx_fast_path_tests tests/test_x86_mmx_fast_path.c)
        target_compile_features(xxemul_x86_mmx_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_x86_mmx_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_x86_mmx_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_mmx_fast_path COMMAND xxemul_x86_mmx_fast_path_tests)
        set_tests_properties(xxemul_x86_mmx_fast_path PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    if(XXEMUL_ENABLE_X86 AND XXEMUL_ENABLE_WINDOWS AND NOT (WIN32 AND BUILD_SHARED_LIBS))
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_executable(xxemul_windows_tls_exceptions_tests tests/test_windows_tls_exceptions.c)
            target_compile_features(xxemul_windows_tls_exceptions_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_tls_exceptions_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_tls_exceptions
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/owned_pe_tls_exceptions.py"
                    --test "$<TARGET_FILE:xxemul_windows_tls_exceptions_tests>"
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-tls-exceptions")
            set_tests_properties(xxemul_windows_tls_exceptions PROPERTIES TIMEOUT 30)
            add_executable(xxemul_packed_loader_tests tests/test_packed_loader.c)
            target_compile_features(xxemul_packed_loader_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_packed_loader_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_packed_loader
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/owned_pe_packer_loader.py"
                    --test "$<TARGET_FILE:xxemul_packed_loader_tests>"
                    --work "${CMAKE_CURRENT_BINARY_DIR}/packed-loader-fixtures")
            set_tests_properties(xxemul_packed_loader PROPERTIES TIMEOUT 60)
        endif()
        add_executable(xxemul_x86_rare_fast_path_tests tests/test_x86_rare_fast_path.c)
        target_compile_features(xxemul_x86_rare_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_x86_rare_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_x86_rare_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_rare_fast_path COMMAND xxemul_x86_rare_fast_path_tests)
        add_executable(xxemul_x86_flat_blocks_tests tests/test_x86_flat_blocks.c)
        target_compile_features(xxemul_x86_flat_blocks_tests PRIVATE c_std_11)
        target_include_directories(xxemul_x86_flat_blocks_tests PRIVATE src)
        target_link_libraries(xxemul_x86_flat_blocks_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_flat_blocks COMMAND xxemul_x86_flat_blocks_tests)
        add_executable(xxemul_x86_x87_fast_path_tests tests/test_x86_x87_fast_path.c)
        target_compile_features(xxemul_x86_x87_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_x86_x87_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_x86_x87_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_x87_fast_path COMMAND xxemul_x86_x87_fast_path_tests)
        add_executable(xxemul_x86_sse_fast_path_tests tests/test_x86_sse_fast_path.c)
        target_compile_features(xxemul_x86_sse_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_x86_sse_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_x86_sse_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_x86_sse_fast_path COMMAND xxemul_x86_sse_fast_path_tests)
    endif()
    if(XXEMUL_ENABLE_MSDOS AND XXEMUL_ENABLE_X86)
        add_executable(xxemul_devices_tests tests/test_devices.c)
        target_link_libraries(xxemul_devices_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_devices COMMAND xxemul_devices_tests)
        add_executable(xxemul_dos_modex_tests tests/test_dos_modex.c)
        target_link_libraries(xxemul_dos_modex_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_dos_modex COMMAND xxemul_dos_modex_tests)
        foreach(component audio pit irq1)
            add_executable(xxemul_dos_${component}_tests tests/test_dos_${component}.c)
            target_link_libraries(xxemul_dos_${component}_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_dos_${component}_tests COMMAND xxemul_dos_${component}_tests)
        endforeach()
    endif()
endif()

if(XXEMUL_BUILD_TESTS AND BUILD_TESTING AND _xxemul_has_tests AND XXEMUL_ENABLE_X86 AND XXEMUL_CDISASM_EXTRA_OPCODES)
    add_executable(xxemul_x86_avx_tests tests/test_x86_avx.c)
    target_compile_features(xxemul_x86_avx_tests PRIVATE c_std_11)
    target_include_directories(xxemul_x86_avx_tests PRIVATE src)
    target_link_libraries(xxemul_x86_avx_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_x86_avx COMMAND xxemul_x86_avx_tests)
endif()

if(XXEMUL_BUILD_TESTS AND BUILD_TESTING AND _xxemul_has_tests AND (NOT _xxemul_full_profile OR NOT XXEMUL_CDISASM_EXTRA_OPCODES))
    include(cmake/xxemul_profile_tests.cmake)
endif()

if(XXEMUL_BUILD_TESTS AND BUILD_TESTING AND _xxemul_has_tests AND _xxemul_full_profile AND XXEMUL_CDISASM_EXTRA_OPCODES)
    foreach(component seh seh_arm arm_callbacks restore_records process_structures process_structures_unit unwind64 unwind_arm context byte_compare fast_path call_paths export_startup named_ordinals msvcp_stream)
        if((component STREQUAL "seh" OR component STREQUAL "seh_arm" OR component STREQUAL "arm_callbacks" OR component STREQUAL "restore_records" OR component STREQUAL "process_structures") OR NOT (WIN32 AND BUILD_SHARED_LIBS))
            add_executable(xxemul_windows_${component}_tests tests/test_windows_${component}.c)
            target_compile_features(xxemul_windows_${component}_tests PRIVATE c_std_11)
            target_include_directories(xxemul_windows_${component}_tests PRIVATE src)
            target_link_libraries(xxemul_windows_${component}_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_windows_${component} COMMAND xxemul_windows_${component}_tests)
            set_tests_properties(xxemul_windows_${component} PROPERTIES TIMEOUT 120)
        endif()
    endforeach()
    if(NOT (WIN32 AND BUILD_SHARED_LIBS))
        add_executable(xxemul_dos_fast_path_tests tests/test_dos_fast_path.c)
        target_compile_features(xxemul_dos_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_dos_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_dos_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_dos_fast_path COMMAND xxemul_dos_fast_path_tests)
        set_tests_properties(xxemul_dos_fast_path PROPERTIES TIMEOUT 300)
        add_test(NAME xxemul_dos_fast_descriptors COMMAND xxemul_dos_fast_path_tests descriptors)
        set_tests_properties(xxemul_dos_fast_descriptors PROPERTIES TIMEOUT 300)
        if(XXEMUL_ENABLE_WIN16)
            add_executable(xxemul_win16_x87_records_tests tests/test_win16_x87_records.c)
            target_compile_features(xxemul_win16_x87_records_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_win16_x87_records_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_win16_x87_records COMMAND xxemul_win16_x87_records_tests)
        endif()
        add_executable(xxemul_linux_linker_start_tests tests/test_linux_linker_start.c)
        target_compile_features(xxemul_linux_linker_start_tests PRIVATE c_std_11)
        target_include_directories(xxemul_linux_linker_start_tests PRIVATE src)
        target_link_libraries(xxemul_linux_linker_start_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_linux_linker_start COMMAND xxemul_linux_linker_start_tests)
        add_executable(xxemul_linux_fast_path_tests tests/test_linux_fast_path.c)
        target_compile_features(xxemul_linux_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_linux_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_linux_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_linux_fast_path COMMAND xxemul_linux_fast_path_tests)
        set_tests_properties(xxemul_linux_fast_path PROPERTIES TIMEOUT 300)
        add_executable(xxemul_arm64_fast_path_tests tests/test_arm64_fast_path.c)
        target_compile_features(xxemul_arm64_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_arm64_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_arm64_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_arm64_fast_path COMMAND xxemul_arm64_fast_path_tests)
        set_tests_properties(xxemul_arm64_fast_path PROPERTIES TIMEOUT 300)
        add_executable(xxemul_arm32_fast_path_tests tests/test_arm32_fast_path.c)
        target_compile_features(xxemul_arm32_fast_path_tests PRIVATE c_std_11)
        target_include_directories(xxemul_arm32_fast_path_tests PRIVATE src)
        target_link_libraries(xxemul_arm32_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_arm32_fast_path COMMAND xxemul_arm32_fast_path_tests)
        set_tests_properties(xxemul_arm32_fast_path PROPERTIES TIMEOUT 300)
        if(XXEMUL_ENABLE_MIPS AND XXEMUL_ENABLE_ELF)
            add_executable(xxemul_mips_fast_path_tests tests/test_mips_fast_path.c)
            target_compile_features(xxemul_mips_fast_path_tests PRIVATE c_std_11)
            target_include_directories(xxemul_mips_fast_path_tests PRIVATE src)
            target_link_libraries(xxemul_mips_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_mips_fast_path COMMAND xxemul_mips_fast_path_tests)
            set_tests_properties(xxemul_mips_fast_path PROPERTIES TIMEOUT 300)
        endif()
        foreach(cpu ppc riscv sparc)
            string(TOUPPER ${cpu} CPU)
            if(NOT (XXEMUL_ENABLE_${CPU} AND XXEMUL_ENABLE_ELF))
                continue()
            endif()
            add_executable(xxemul_${cpu}_fast_path_tests tests/test_${cpu}_fast_path.c)
            target_compile_features(xxemul_${cpu}_fast_path_tests PRIVATE c_std_11)
            target_include_directories(xxemul_${cpu}_fast_path_tests PRIVATE src)
            target_link_libraries(xxemul_${cpu}_fast_path_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_${cpu}_fast_path COMMAND xxemul_${cpu}_fast_path_tests)
            set_tests_properties(xxemul_${cpu}_fast_path PROPERTIES TIMEOUT 300)
        endforeach()
        add_executable(xxemul_arm64_atomic_tests tests/test_arm64_atomic.c)
        target_compile_features(xxemul_arm64_atomic_tests PRIVATE c_std_11)
        target_include_directories(xxemul_arm64_atomic_tests PRIVATE src)
        target_link_libraries(xxemul_arm64_atomic_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_arm64_atomic COMMAND xxemul_arm64_atomic_tests)
    endif()
    # byte_compare does an exhaustive byte-for-byte scan and legitimately runs
    # well past 120 s on a Debug build of this machine (it passes, exit 0); give
    # it a wider ctest window so a slow-but-correct run is not reported as a
    # spurious timeout failure.
    if(TEST xxemul_windows_byte_compare)
        set_tests_properties(xxemul_windows_byte_compare PROPERTIES TIMEOUT 600)
    endif()
    # November 2026 research baseline tests (VCL state, RTL/LZNT1, MMX,
    # string segment bases); registered natively so `ctest` covers them
    # without the external research harness.
    add_executable(xxemul_windows_vcl_state_tests tests/test_windows_vcl_state.c)
    target_link_libraries(xxemul_windows_vcl_state_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_windows_vcl_state COMMAND xxemul_windows_vcl_state_tests)
    set_tests_properties(xxemul_windows_vcl_state PROPERTIES TIMEOUT 120)
    add_executable(xxemul_x86_string_segment_base_tests tests/test_x86_string_segment_base.c)
    target_link_libraries(xxemul_x86_string_segment_base_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_x86_string_segment_base COMMAND xxemul_x86_string_segment_base_tests)
    add_executable(xxemul_x86_ebp_disp32_store_tests tests/test_x86_ebp_disp32_store.c)
    target_link_libraries(xxemul_x86_ebp_disp32_store_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_x86_ebp_disp32_store COMMAND xxemul_x86_ebp_disp32_store_tests)
    # 2026-12-02 research regression: SEH frames registered BY guest code
    # (mov fs:[0], esp) are installed in the TEB but ignored by exception
    # dispatch, which only walks the host-cached seh_head (UPX Lock 1.0 wall;
    # see CHANGELOG-20261120.md 2026-12-02). WILL_FAIL until the engine
    # consults the TEB chain in dispatch; remove the property with the fix.
    add_executable(xxemul_windows_seh_guest_install_tests tests/test_windows_seh_guest_install.c)
    target_compile_features(xxemul_windows_seh_guest_install_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_windows_seh_guest_install_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_windows_seh_guest_install COMMAND xxemul_windows_seh_guest_install_tests)
    add_executable(xxemul_windows_apc_tests tests/test_windows_apc.c)
    target_compile_features(xxemul_windows_apc_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_windows_apc_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_windows_apc COMMAND xxemul_windows_apc_tests)
    add_executable(xxemul_windows_clipboard_tests tests/test_windows_clipboard.c)
    target_compile_features(xxemul_windows_clipboard_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_windows_clipboard_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_windows_clipboard COMMAND xxemul_windows_clipboard_tests)
    set_tests_properties(xxemul_windows_seh_guest_install PROPERTIES TIMEOUT 120)
    add_executable(xxemul_x86_mmx_tests tests/test_x86_mmx.c)
    target_link_libraries(xxemul_x86_mmx_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
    add_test(NAME xxemul_x86_mmx COMMAND xxemul_x86_mmx_tests)
    add_executable(xxemul_x86_mmx_windows_tests tests/test_x86_mmx_windows.c)
    target_link_libraries(xxemul_x86_mmx_windows_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_x86_mmx_windows COMMAND xxemul_x86_mmx_windows_tests)
    # The bridge and thread tests use POSIX-only sources (like the registry-temp tests below).
    if(UNIX)
    if(TARGET xxbyte::xxbyte)
        add_executable(xxemul_x86_mmx_bridge_tests tests/test_x86_mmx_bridge.c)
        target_include_directories(xxemul_x86_mmx_bridge_tests PRIVATE src)
        target_link_libraries(xxemul_x86_mmx_bridge_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib xxbyte::xxbyte)
    else()
        add_executable(xxemul_x86_mmx_bridge_tests tests/test_x86_mmx_bridge.c)
        target_include_directories(xxemul_x86_mmx_bridge_tests PRIVATE src)
        target_link_libraries(xxemul_x86_mmx_bridge_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    endif()
    add_executable(xxemul_x86_mmx_threads_tests tests/test_x86_mmx_threads.c)
    target_link_libraries(xxemul_x86_mmx_threads_tests PRIVATE xxemul::xxemul)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/owned-mmx-bridge")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/owned-mmx-threads")
        add_test(NAME xxemul_x86_mmx_bridge
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_native_bridge.py"
                --exe "$<TARGET_FILE:xxemul_x86_mmx_bridge_tests>"
                --work "${CMAKE_CURRENT_BINARY_DIR}/owned-mmx-bridge")
        add_test(NAME xxemul_x86_mmx_threads
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                --test "$<TARGET_FILE:xxemul_x86_mmx_threads_tests>"
                --work "${CMAKE_CURRENT_BINARY_DIR}/owned-mmx-threads")
    else()
        add_test(NAME xxemul_x86_mmx_bridge COMMAND xxemul_x86_mmx_bridge_tests)
        add_test(NAME xxemul_x86_mmx_threads COMMAND xxemul_x86_mmx_threads_tests)
    endif()
    endif()
    add_executable(xxemul_windows_rtl_decompress_buffer_tests tests/test_windows_rtl_decompress_buffer.c)
    target_link_libraries(xxemul_windows_rtl_decompress_buffer_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_windows_rtl_decompress_buffer COMMAND xxemul_windows_rtl_decompress_buffer_tests)
    set_tests_properties(xxemul_windows_rtl_decompress_buffer PROPERTIES TIMEOUT 120)
    add_executable(xxemul_x86_tsc_tests tests/test_x86_tsc.c)
    target_link_libraries(xxemul_x86_tsc_tests PRIVATE xxemul::xxemul xxfclib::xxfclib cdisasm::cdisasm)
    add_test(NAME xxemul_x86_tsc COMMAND xxemul_x86_tsc_tests)
    add_executable(xxemul_x86_descriptor_tests tests/test_x86_descriptors.c)
    target_link_libraries(xxemul_x86_descriptor_tests PRIVATE xxemul::xxemul xxfclib::xxfclib cdisasm::cdisasm)
    add_test(NAME xxemul_x86_descriptors COMMAND xxemul_x86_descriptor_tests)
    add_executable(xxemul_dos_cpu_faults_tests tests/test_dos_cpu_faults.c)
    target_link_libraries(xxemul_dos_cpu_faults_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_cpu_faults_tests COMMAND xxemul_dos_cpu_faults_tests)
    set_tests_properties(xxemul_dos_cpu_faults_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_exec_tests tests/test_dos_exec.c)
    target_link_libraries(xxemul_dos_exec_tests PRIVATE xxemul::xxemul xxfclib::xxfclib cdisasm::cdisasm)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dos-exec-run")
    add_test(NAME xxemul_dos_exec_tests COMMAND xxemul_dos_exec_tests "${CMAKE_CURRENT_BINARY_DIR}/dos-exec-run")
    set_tests_properties(xxemul_dos_exec_tests PROPERTIES TIMEOUT 30
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dos-exec-run")
    add_executable(xxemul_dos_irq0_tests tests/test_dos_irq0.c)
    target_link_libraries(xxemul_dos_irq0_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_irq0_tests COMMAND xxemul_dos_irq0_tests)
    set_tests_properties(xxemul_dos_irq0_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dpmi_installation_tests tests/test_dpmi_installation.c)
    target_link_libraries(xxemul_dpmi_installation_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dpmi_installation_tests COMMAND xxemul_dpmi_installation_tests)
    set_tests_properties(xxemul_dpmi_installation_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_xms_mouse_tests tests/test_dos_xms_mouse.c)
    target_link_libraries(xxemul_dos_xms_mouse_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_xms_mouse_tests COMMAND xxemul_dos_xms_mouse_tests)
    set_tests_properties(xxemul_dos_xms_mouse_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_string_segments_tests tests/test_dos_string_segments.c)
    target_link_libraries(xxemul_dos_string_segments_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_string_segments_tests COMMAND xxemul_dos_string_segments_tests)
    set_tests_properties(xxemul_dos_string_segments_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_mz_compat_tests tests/test_dos_mz_compat.c)
    target_link_libraries(xxemul_dos_mz_compat_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_mz_compat_tests COMMAND xxemul_dos_mz_compat_tests)
    set_tests_properties(xxemul_dos_mz_compat_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_bios_clock_tests tests/test_dos_bios_clock.c)
    target_link_libraries(xxemul_dos_bios_clock_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_bios_clock_tests COMMAND xxemul_dos_bios_clock_tests)
    set_tests_properties(xxemul_dos_bios_clock_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_bios_keyboard_tests tests/test_dos_bios_keyboard.c)
    target_link_libraries(xxemul_dos_bios_keyboard_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_dos_bios_keyboard_tests COMMAND xxemul_dos_bios_keyboard_tests)
    add_executable(xxemul_dos_vga_tests tests/test_dos_vga.c)
    target_link_libraries(xxemul_dos_vga_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_vga_tests COMMAND xxemul_dos_vga_tests)
    add_executable(xxemul_dos_text_services_tests tests/test_dos_text_services.c)
    target_link_libraries(xxemul_dos_text_services_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_text_services_tests COMMAND xxemul_dos_text_services_tests)
    set_tests_properties(xxemul_dos_text_services_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_x87_extended_tests tests/test_x87_extended.c)
    target_link_libraries(xxemul_x87_extended_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_x87_extended_tests COMMAND xxemul_x87_extended_tests)
    set_tests_properties(xxemul_x87_extended_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_dos_file_services_tests tests/test_dos_file_services.c)
    target_link_libraries(xxemul_dos_file_services_tests PRIVATE xxemul::xxemul)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dos-file-services-run")
    add_test(NAME xxemul_dos_file_services_tests COMMAND xxemul_dos_file_services_tests)
    set_tests_properties(xxemul_dos_file_services_tests PROPERTIES TIMEOUT 30
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dos-file-services-run")
    add_executable(xxemul_windows_modules_tests tests/test_windows_modules.c)
    target_link_libraries(xxemul_windows_modules_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_windows_modules_tests COMMAND xxemul_windows_modules_tests)
    set_tests_properties(xxemul_windows_modules_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_windows_runtime_tests tests/test_windows_runtime_edges.c)
    target_link_libraries(xxemul_windows_runtime_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_windows_runtime_tests COMMAND xxemul_windows_runtime_tests)
    set_tests_properties(xxemul_windows_runtime_tests PROPERTIES TIMEOUT 30)
    foreach(component format version heap crt_startup crt_math crt_secure crt_onexit crt_new ucrt_stdio crt_paths mapping memory_status locale startup_abi runtime_services crt_exception cxx_exceptions fh4 longjmp unicode_paths rtti_names msvcp_sync msvcp_locale)
        add_executable(xxemul_windows_${component}_tests tests/test_windows_${component}.c)
        target_link_libraries(xxemul_windows_${component}_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_windows_${component}_tests COMMAND xxemul_windows_${component}_tests)
        set_tests_properties(xxemul_windows_${component}_tests PROPERTIES TIMEOUT 30)
    endforeach()
    add_executable(xxemul_x87_integer_tests tests/test_x87_integer.c)
    target_link_libraries(xxemul_x87_integer_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_x87_integer_tests COMMAND xxemul_x87_integer_tests)
    set_tests_properties(xxemul_x87_integer_tests PROPERTIES TIMEOUT 30)
    if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_executable(xxemul_windows_unwind_regression_tests tests/test_windows_unwind_regression.c)
            target_compile_features(xxemul_windows_unwind_regression_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_unwind_regression_tests PRIVATE xxemul::xxemul)
            foreach(point 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18)
                add_test(NAME xxemul_windows_unwind_regression_${point}
                    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_unwind_regression.py"
                        --test $<TARGET_FILE:xxemul_windows_unwind_regression_tests>
                        --work "${CMAKE_CURRENT_BINARY_DIR}/windows-unwind-regression-${point}" --compiler "${CMAKE_C_COMPILER}" ${point})
                set_tests_properties(xxemul_windows_unwind_regression_${point} PROPERTIES TIMEOUT 300)
            endforeach()
            add_test(NAME xxemul_windows_threadpool_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_unwind_regression.py"
                    --test $<TARGET_FILE:xxemul_windows_unwind_regression_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-threadpool-tests" --compiler "${CMAKE_C_COMPILER}" 19)
            set_tests_properties(xxemul_windows_threadpool_tests PROPERTIES TIMEOUT 300)
            add_executable(xxemul_windows_scratch_tests tests/test_windows_scratch.c)
            target_compile_features(xxemul_windows_scratch_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_scratch_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_scratch_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_scratch.py"
                    --test $<TARGET_FILE:xxemul_windows_scratch_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-scratch-tests" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_scratch_tests PROPERTIES TIMEOUT 300)
            add_executable(xxemul_windows_scratch_round2_tests tests/test_windows_scratch_round2.c)
            target_compile_features(xxemul_windows_scratch_round2_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_scratch_round2_tests PRIVATE xxemul::xxemul oleaut32)
            add_test(NAME xxemul_windows_scratch_round2_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_scratch_round2.py"
                    --test $<TARGET_FILE:xxemul_windows_scratch_round2_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-scratch-round2-tests" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_scratch_round2_tests PROPERTIES TIMEOUT 300)
            add_executable(xxemul_windows_scratch_round3_tests tests/test_windows_scratch_round3.c)
            target_compile_features(xxemul_windows_scratch_round3_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_scratch_round3_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_scratch_round3_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_scratch_round3.py"
                    --test $<TARGET_FILE:xxemul_windows_scratch_round3_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-scratch-round3-tests" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_scratch_round3_tests PROPERTIES TIMEOUT 900)
            add_test(NAME xxemul_windows_file_open_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_file_open.py"
                    --test $<TARGET_FILE:xxemul_windows_scratch_round3_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-file-open-tests" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_file_open_tests PROPERTIES TIMEOUT 300)
            add_executable(xxemul_windows_crt_guest_tests tests/test_windows_crt_guest.c)
            target_compile_features(xxemul_windows_crt_guest_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_windows_crt_guest_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_crt_guest_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_crt_guests.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-crt-guest-tests" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_crt_guest_tests PROPERTIES TIMEOUT 300)
            add_test(NAME xxemul_windows_msvcp_filesystem
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_msvcp_filesystem.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-msvcp-filesystem" --compiler "${CMAKE_C_COMPILER}")
            set_tests_properties(xxemul_windows_msvcp_filesystem PROPERTIES TIMEOUT 300)
            add_test(NAME xxemul_windows_msvcp_pmr
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_msvcp_filesystem.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-msvcp-pmr" --compiler "${CMAKE_C_COMPILER}"
                    --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_msvcp_pmr_guest.cpp"
                    --expect "msvcp memory resources ok")
            set_tests_properties(xxemul_windows_msvcp_pmr PROPERTIES TIMEOUT 300)
            add_test(NAME xxemul_windows_msvcp_locale_facets
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_msvcp_filesystem.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-msvcp-locale-facets" --compiler "${CMAKE_C_COMPILER}"
                    --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_msvcp_locale_facets_guest.cpp"
                    --expect [=[-...12_34_567 12_34_567,25 inventory-confirmed missing
2024-02-29 17:06:09 12345]=])
            set_tests_properties(xxemul_windows_msvcp_locale_facets PROPERTIES TIMEOUT 300)
            add_test(NAME xxemul_windows_msvcp_round2_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_msvcp_filesystem.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-msvcp-round2" --compiler "${CMAKE_C_COMPILER}"
                    --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_msvcp_round2_guest.cpp"
                    --expect "MSVC clock, once, errors, stream exceptions and file I/O passed")
            set_tests_properties(xxemul_windows_msvcp_round2_tests PROPERTIES TIMEOUT 300)
            add_test(NAME xxemul_windows_msvcp_file_lines
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_msvcp_filesystem.py"
                    --test $<TARGET_FILE:xxemul_windows_crt_guest_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-msvcp-file-lines" --compiler "${CMAKE_C_COMPILER}"
                    --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_windows_msvcp_file_lines_guest.cpp"
                    --expect 200000 --bits 64 --crt MD --optimize --timeout 120)
            set_tests_properties(xxemul_windows_msvcp_file_lines PROPERTIES TIMEOUT 240)
        endif()
    endif()
    if(UNIX)
        foreach(component crt_extensions profile find legacy_file legacy_write)
            add_executable(xxemul_windows_${component}_tests tests/test_windows_${component}.c)
            target_link_libraries(xxemul_windows_${component}_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_${component}_tests COMMAND xxemul_windows_${component}_tests)
            set_tests_properties(xxemul_windows_${component}_tests PROPERTIES TIMEOUT 30)
        endforeach()
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            foreach(component environment_cwd children resources move startup_info child_review dll dll_resources dll_edges resource_generations tls main_dll)
                add_executable(xxemul_windows_${component}_tests tests/test_windows_${component}.c)
                target_link_libraries(xxemul_windows_${component}_tests PRIVATE xxemul::xxemul)
                target_compile_features(xxemul_windows_${component}_tests PRIVATE c_std_11)
                add_test(NAME xxemul_windows_${component}_tests
                    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_guest_tests.py"
                        --test $<TARGET_FILE:xxemul_windows_${component}_tests>
                        --work "${CMAKE_CURRENT_BINARY_DIR}/windows-${component}-tests" --mode ${component})
                set_tests_properties(xxemul_windows_${component}_tests PROPERTIES TIMEOUT 180)
            endforeach()
            add_executable(xxemul_windows_registry_temp_tests tests/test_windows_registry_temp.c)
            target_link_libraries(xxemul_windows_registry_temp_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_registry_temp_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_registry_temp_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-registry-tests")
            set_tests_properties(xxemul_windows_registry_temp_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_threads_tests tests/test_windows_threads.c)
            target_link_libraries(xxemul_windows_threads_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_threads_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_threads_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-thread-tests")
            set_tests_properties(xxemul_windows_threads_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_startup_context_tests tests/test_windows_startup_context.c)
            target_link_libraries(xxemul_windows_startup_context_tests PRIVATE xxemul::xxemul)
            target_compile_features(xxemul_windows_startup_context_tests PRIVATE c_std_11)
            add_test(NAME xxemul_windows_startup_context_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_startup_context_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-startup-context-tests")
            set_tests_properties(xxemul_windows_startup_context_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_dialog_tests tests/test_windows_dialog.c)
            target_link_libraries(xxemul_windows_dialog_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_dialog_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_dialog_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-dialog-tests" --dialogs)
            set_tests_properties(xxemul_windows_dialog_tests PROPERTIES TIMEOUT 60)
    add_executable(xxemul_windows_find_window_tests tests/test_windows_find_window.c)
            target_link_libraries(xxemul_windows_find_window_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_find_window_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_find_window_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-find-window-tests" --dialogs)
    set_tests_properties(xxemul_windows_find_window_tests PROPERTIES TIMEOUT 60)
    add_executable(xxemul_windows_user_objects_tests tests/test_windows_user_objects.c)
    target_link_libraries(xxemul_windows_user_objects_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_windows_user_objects_tests
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
            --test $<TARGET_FILE:xxemul_windows_user_objects_tests>
            --work "${CMAKE_CURRENT_BINARY_DIR}/windows-user-objects-tests")
    set_tests_properties(xxemul_windows_user_objects_tests PROPERTIES TIMEOUT 60)
    add_executable(xxemul_windows_toolhelp_tests tests/test_windows_toolhelp.c)
            target_link_libraries(xxemul_windows_toolhelp_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_toolhelp_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_toolhelp_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-toolhelp-tests" --processes)
            set_tests_properties(xxemul_windows_toolhelp_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_pointer_checks_tests tests/test_windows_pointer_checks.c)
            target_link_libraries(xxemul_windows_pointer_checks_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_pointer_checks_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_pointer_checks_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-pointer-checks-tests")
            set_tests_properties(xxemul_windows_pointer_checks_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_system_module_files_tests tests/test_windows_system_module_files.c)
            target_link_libraries(xxemul_windows_system_module_files_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_system_module_files_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_system_module_files_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-system-module-files-tests")
            set_tests_properties(xxemul_windows_system_module_files_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_copied_module_thunks_tests tests/test_windows_copied_module_thunks.c)
            target_link_libraries(xxemul_windows_copied_module_thunks_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_copied_module_thunks_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_copied_module_thunks_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/tests/windows_copied_module_thunks")
            set_tests_properties(xxemul_windows_copied_module_thunks_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_local_time_tests tests/test_windows_local_time.c)
            target_link_libraries(xxemul_windows_local_time_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_local_time_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_local_time_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-local-time-tests")
            set_tests_properties(xxemul_windows_local_time_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_nt_process_tests tests/test_windows_nt_process.c)
            target_link_libraries(xxemul_windows_nt_process_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_nt_process_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_nt_process_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-nt-process-tests" --processes)
            set_tests_properties(xxemul_windows_nt_process_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_gui_abi_tests tests/test_windows_gui_abi.c)
            target_link_libraries(xxemul_windows_gui_abi_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_gui_abi_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_gui_abi_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-gui-abi-tests")
            set_tests_properties(xxemul_windows_gui_abi_tests PROPERTIES TIMEOUT 60)
            add_executable(xxemul_windows_file_commit_tests tests/test_windows_file_commit.c)
            target_link_libraries(xxemul_windows_file_commit_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_windows_file_commit_tests
                COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_windows_registry_temp.py"
                    --test $<TARGET_FILE:xxemul_windows_file_commit_tests>
                    --work "${CMAKE_CURRENT_BINARY_DIR}/windows-file-commit-tests")
            set_tests_properties(xxemul_windows_file_commit_tests PROPERTIES TIMEOUT 60
                ENVIRONMENT "TEST_FILE_ATTRIBUTES=1;TEST_HANDLE_COUNT=1")
        endif()
    endif()
    add_executable(xxemul_dos_load_base_tests tests/test_dos_load_base.c)
    target_link_libraries(xxemul_dos_load_base_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dos_load_base_tests COMMAND xxemul_dos_load_base_tests)
    set_tests_properties(xxemul_dos_load_base_tests PROPERTIES TIMEOUT 30)
    add_executable(xxemul_amiga_hunk_tests tests/test_amiga_hunk.c)
    target_link_libraries(xxemul_amiga_hunk_tests PRIVATE xxemul::xxemul)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/amiga-hunk-tests")
    add_test(NAME xxemul_amiga_hunk_tests COMMAND xxemul_amiga_hunk_tests)
    set_tests_properties(xxemul_amiga_hunk_tests PROPERTIES TIMEOUT 60
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/amiga-hunk-tests")
    add_executable(xxemul_amiga_comm_tests tests/test_amiga_comm.c)
    target_link_libraries(xxemul_amiga_comm_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_amiga_comm_tests COMMAND xxemul_amiga_comm_tests)
    set_tests_properties(xxemul_amiga_comm_tests PROPERTIES TIMEOUT 60)

    add_executable(xxemul_atarist_tests tests/test_atarist.c)
    target_link_libraries(xxemul_atarist_tests PRIVATE xxemul::xxemul)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/atarist-tests")
    add_test(NAME xxemul_atarist_tests COMMAND xxemul_atarist_tests)
    set_tests_properties(xxemul_atarist_tests PROPERTIES TIMEOUT 60
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/atarist-tests")

    add_executable(xxemul_m68k_tests tests/test_m68k.c)
    target_include_directories(xxemul_m68k_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_m68k_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_m68k_tests COMMAND xxemul_m68k_tests)

    add_executable(xxemul_mips_tests tests/test_mips.c)
    target_link_libraries(xxemul_mips_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_mips_tests COMMAND xxemul_mips_tests)

    add_executable(xxemul_mips64_tests tests/test_mips64.c)
    target_link_libraries(xxemul_mips64_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_mips64_tests COMMAND xxemul_mips64_tests)
    add_executable(xxemul_arm_memory_hook_tests tests/test_arm_memory_hooks.c)
    target_link_libraries(xxemul_arm_memory_hook_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_arm_memory_hook_tests COMMAND xxemul_arm_memory_hook_tests)
    add_executable(xxemul_linux_abi_tests tests/test_linux_abis.c)
    target_include_directories(xxemul_linux_abi_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_linux_abi_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_linux_abi_tests COMMAND xxemul_linux_abi_tests)
    add_executable(xxemul_console_input_tests tests/test_console_input.c)
    target_include_directories(xxemul_console_input_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_console_input_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_console_input_tests COMMAND xxemul_console_input_tests)
    add_executable(xxemul_linux_comm_tests tests/test_linux_comm.c)
    target_include_directories(xxemul_linux_comm_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_linux_comm_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_linux_comm_tests COMMAND xxemul_linux_comm_tests)
    add_executable(xxemul_linux_signal_tests tests/test_linux_signal.c)
    target_include_directories(xxemul_linux_signal_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_linux_signal_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_linux_signal_tests COMMAND xxemul_linux_signal_tests)
    add_executable(xxemul_linux_net_tests tests/test_linux_net.c)
    target_include_directories(xxemul_linux_net_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_linux_net_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_linux_net_tests COMMAND xxemul_linux_net_tests)
    add_executable(xxemul_freebsd_abi_tests tests/test_freebsd_abi.c)
    target_include_directories(xxemul_freebsd_abi_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_freebsd_abi_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_freebsd_abi_tests COMMAND xxemul_freebsd_abi_tests)
    add_executable(xxemul_freebsd_comm_tests tests/test_freebsd_comm.c)
    target_include_directories(xxemul_freebsd_comm_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_freebsd_comm_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_freebsd_comm_tests COMMAND xxemul_freebsd_comm_tests)
    add_executable(xxemul_freebsd_signal_tests tests/test_freebsd_signal.c)
    target_include_directories(xxemul_freebsd_signal_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_freebsd_signal_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_freebsd_signal_tests COMMAND xxemul_freebsd_signal_tests)
    add_executable(xxemul_freebsd_threads_tests tests/test_freebsd_threads.c)
    target_include_directories(xxemul_freebsd_threads_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_freebsd_threads_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_freebsd_threads_tests COMMAND xxemul_freebsd_threads_tests)
    add_executable(xxemul_freebsd_dynamic_tests tests/test_freebsd_dynamic.c)
    target_include_directories(xxemul_freebsd_dynamic_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_freebsd_dynamic_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_freebsd_dynamic_tests COMMAND xxemul_freebsd_dynamic_tests)
    add_executable(xxemul_netbsd_tests tests/test_netbsd.c)
    target_include_directories(xxemul_netbsd_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_netbsd_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_netbsd_tests COMMAND xxemul_netbsd_tests)
    add_executable(xxemul_openbsd_tests tests/test_openbsd.c)
    target_include_directories(xxemul_openbsd_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_openbsd_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_openbsd_tests COMMAND xxemul_openbsd_tests)
    add_executable(xxemul_bsd_fork_tests tests/test_bsd_fork.c)
    target_include_directories(xxemul_bsd_fork_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_bsd_fork_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_bsd_fork_tests COMMAND xxemul_bsd_fork_tests)
    add_executable(xxemul_x86_packed_tests tests/test_x86_packed.c)
    target_include_directories(xxemul_x86_packed_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xxemul_x86_packed_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_x86_packed_tests COMMAND xxemul_x86_packed_tests)
    if(XXEMUL_CDISASM_EXTRA_OPCODES)
        add_executable(xxemul_cdisasm_x87_tests tests/test_cdisasm_x87.c)
        target_link_libraries(xxemul_cdisasm_x87_tests PRIVATE cdisasm::cdisasm)
        add_test(NAME xxemul_cdisasm_x87_tests COMMAND xxemul_cdisasm_x87_tests)
        add_executable(xxemul_x87_tests tests/test_xxemul_x87.c)
        target_link_libraries(xxemul_x87_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_x87_tests COMMAND xxemul_x87_tests)
        add_executable(xxemul_x87_legacy_tests tests/test_x87_legacy.c)
        target_link_libraries(xxemul_x87_legacy_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_x87_legacy_tests COMMAND xxemul_x87_legacy_tests)
        add_executable(xxemul_arm_cache_tests tests/test_arm_cache.c)
        target_link_libraries(xxemul_arm_cache_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_arm_cache_tests COMMAND xxemul_arm_cache_tests)
        add_executable(xxemul_arm_crc_tests tests/test_arm_crc.c)
        target_link_libraries(xxemul_arm_crc_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_arm_crc_tests COMMAND xxemul_arm_crc_tests)
        add_executable(xxemul_arm_literal_tests tests/test_arm_literal.c)
        target_link_libraries(xxemul_arm_literal_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_arm_literal_tests COMMAND xxemul_arm_literal_tests)
        add_executable(xxemul_arm_bitops_tests tests/test_arm_bitops.c)
        target_link_libraries(xxemul_arm_bitops_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_arm_bitops_tests COMMAND xxemul_arm_bitops_tests)
    endif()
    add_executable(xxemul_disassemble_at_tests tests/test_disassemble_at.c)
    target_compile_features(xxemul_disassemble_at_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_disassemble_at_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_disassemble_at_tests COMMAND xxemul_disassemble_at_tests)
    add_executable(xxemul_tests tests/test_xxemul.c)
    target_compile_features(xxemul_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_tests PRIVATE
        xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    add_test(NAME xxemul_tests COMMAND xxemul_tests)

    if(TARGET xxemul_cli)
        add_test(NAME xxemul_cli_6502_default COMMAND xxemul_cli 6502 0 02)
        add_test(NAME xxemul_cli_z80_undocumented COMMAND xxemul_cli --undocumented z80 0 cb 30 76)
        add_test(NAME xxemul_cli_z80_no_undocumented COMMAND xxemul_cli --no-undocumented z80 0 cb 30 76)
        set_tests_properties(xxemul_cli_z80_no_undocumented PROPERTIES PASS_REGULAR_EXPRESSION "stop: decode error")
    endif()

    foreach(test_case IN ITEMS cpu_profiles mips_profiles m68k_profiles ppc_execution spu_execution retro_mos65xx z80_execution retro_m680x)
        add_executable(xxemul_${test_case}_tests tests/test_${test_case}.c)
        target_compile_features(xxemul_${test_case}_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_${test_case}_tests PRIVATE xxemul::xxemul cdisasm::cdisasm)
        add_test(NAME xxemul_${test_case}_tests COMMAND xxemul_${test_case}_tests)
    endforeach()

    add_executable(xxemul_elf_shared_tests tests/test_elf_shared.c)
    target_compile_features(xxemul_elf_shared_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_elf_shared_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_elf_shared_tests COMMAND xxemul_elf_shared_tests)
    set(XXEMUL_TEST_MIPS_C_COMPILER "" CACHE FILEPATH "Existing MIPS Linux GCC cross compiler supporting both o32 byte orders")
    if(Python3_Interpreter_FOUND AND EXISTS "${XXEMUL_TEST_MIPS_C_COMPILER}")
        add_executable(xxemul_elf_primary_mips_tests tests/test_elf_primary_mips.c)
        target_link_libraries(xxemul_elf_primary_mips_tests PRIVATE xxemul::xxemul)
        target_compile_features(xxemul_elf_primary_mips_tests PRIVATE c_std_11)
        add_executable(xxemul_elf_shared_mips_imports_tests tests/test_elf_shared_mips_imports.c)
        target_link_libraries(xxemul_elf_shared_mips_imports_tests PRIVATE xxemul::xxemul)
        target_compile_features(xxemul_elf_shared_mips_imports_tests PRIVATE c_std_11)
        add_test(NAME xxemul_elf_primary_mips_tests
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_elf_primary_mips_tests.py"
                --test $<TARGET_FILE:xxemul_elf_primary_mips_tests>
                --imports-test $<TARGET_FILE:xxemul_elf_shared_mips_imports_tests>
                --work "${CMAKE_CURRENT_BINARY_DIR}/elf-primary-mips"
                --compiler "${XXEMUL_TEST_MIPS_C_COMPILER}")
        set_tests_properties(xxemul_elf_primary_mips_tests PROPERTIES TIMEOUT 180)
    endif()
    set(XXEMUL_TEST_MIPS64_C_COMPILER "${XXEMUL_TEST_MIPS_C_COMPILER}" CACHE FILEPATH "Existing MIPS Linux GCC supporting n64 LE/BE shared libraries")
    if(Python3_Interpreter_FOUND AND EXISTS "${XXEMUL_TEST_MIPS64_C_COMPILER}")
        add_executable(xxemul_elf_primary_mips64_tests tests/test_elf_primary_mips64.c)
        target_link_libraries(xxemul_elf_primary_mips64_tests PRIVATE xxemul::xxemul)
        add_executable(xxemul_linux_mips64_tests tests/test_linux_mips64.c)
        target_include_directories(xxemul_linux_mips64_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_link_libraries(xxemul_linux_mips64_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_elf_primary_mips64_tests
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_elf_primary_mips64_tests.py"
                --test $<TARGET_FILE:xxemul_elf_primary_mips64_tests>
                --kernel-test $<TARGET_FILE:xxemul_linux_mips64_tests>
                --work "${CMAKE_CURRENT_BINARY_DIR}/elf-primary-mips64"
                --compiler "${XXEMUL_TEST_MIPS64_C_COMPILER}")
        set_tests_properties(xxemul_elf_primary_mips64_tests PROPERTIES TIMEOUT 180)
    endif()
    add_executable(xxemul_arm_thumb_state_tests tests/test_arm_thumb_state.c)
    target_link_libraries(xxemul_arm_thumb_state_tests PRIVATE xxemul::xxemul)
    target_compile_features(xxemul_arm_thumb_state_tests PRIVATE c_std_11)
    add_test(NAME xxemul_arm_thumb_state_tests COMMAND xxemul_arm_thumb_state_tests)
    set_tests_properties(xxemul_arm_thumb_state_tests PROPERTIES TIMEOUT 30)
    set(XXEMUL_TEST_ARM_C_COMPILER "" CACHE FILEPATH "Existing ARM Linux GCC cross compiler for shared-library tests")
    set(XXEMUL_TEST_ARM64_C_COMPILER "" CACHE FILEPATH "Existing AArch64 Linux GCC cross compiler for shared-library tests")
    if(Python3_Interpreter_FOUND AND EXISTS "${XXEMUL_TEST_ARM_C_COMPILER}" AND EXISTS "${XXEMUL_TEST_ARM64_C_COMPILER}")
        add_executable(xxemul_elf_primary_arm_tests tests/test_elf_primary_arm.c)
        target_link_libraries(xxemul_elf_primary_arm_tests PRIVATE xxemul::xxemul)
        target_compile_features(xxemul_elf_primary_arm_tests PRIVATE c_std_11)
        add_executable(xxemul_linux_tmpfile_tests tests/test_linux_tmpfile.c)
        target_link_libraries(xxemul_linux_tmpfile_tests PRIVATE xxemul::xxemul)
        target_compile_features(xxemul_linux_tmpfile_tests PRIVATE c_std_11)
        add_test(NAME xxemul_elf_primary_arm_tests
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_elf_primary_arm_tests.py"
                --test $<TARGET_FILE:xxemul_elf_primary_arm_tests>
                --tmpfile-test $<TARGET_FILE:xxemul_linux_tmpfile_tests>
                --work "${CMAKE_CURRENT_BINARY_DIR}/elf-primary-arm"
                --arm-compiler "${XXEMUL_TEST_ARM_C_COMPILER}"
                --arm64-compiler "${XXEMUL_TEST_ARM64_C_COMPILER}")
        set_tests_properties(xxemul_elf_primary_arm_tests PROPERTIES TIMEOUT 180)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_Interpreter_FOUND AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|i[3-6]86)$" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(xxemul_elf_primary_tests tests/test_elf_primary.c)
        target_compile_features(xxemul_elf_primary_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_elf_primary_tests PRIVATE xxemul::xxemul)
        add_executable(xxemul_linux_auxv_tests tests/test_linux_auxv.c)
        target_compile_features(xxemul_linux_auxv_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_linux_auxv_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_elf_primary_tests
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_elf_primary_tests.py"
                --test $<TARGET_FILE:xxemul_elf_primary_tests>
                --auxv-test $<TARGET_FILE:xxemul_linux_auxv_tests>
                --work "${CMAKE_CURRENT_BINARY_DIR}/elf-primary"
                --compiler "${CMAKE_C_COMPILER}")
        set_tests_properties(xxemul_elf_primary_tests PROPERTIES TIMEOUT 120)
    endif()
    add_executable(xxemul_format_tests tests/test_formats.c)
    target_compile_features(xxemul_format_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_format_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_format_tests COMMAND xxemul_format_tests)
    if(NOT WIN32)
        add_executable(xxemul_darwin_libc_tests tests/test_darwin_libc.c)
        target_compile_features(xxemul_darwin_libc_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_libc_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_libc_tests COMMAND xxemul_darwin_libc_tests)

        add_executable(xxemul_darwin_memory_tests tests/test_darwin_memory.c)
        target_compile_features(xxemul_darwin_memory_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_memory_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_memory_tests COMMAND xxemul_darwin_memory_tests)

        if(APPLE)
            add_executable(xxemul_darwin_bzip2_tests tests/test_darwin_bzip2.c)
            target_compile_features(xxemul_darwin_bzip2_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_darwin_bzip2_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_darwin_bzip2_tests COMMAND xxemul_darwin_bzip2_tests)
            set_tests_properties(xxemul_darwin_bzip2_tests PROPERTIES SKIP_RETURN_CODE 77)

            add_executable(xxemul_darwin_zlib_tests tests/test_darwin_zlib.c)
            target_compile_features(xxemul_darwin_zlib_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_darwin_zlib_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_darwin_zlib_tests COMMAND xxemul_darwin_zlib_tests)
            set_tests_properties(xxemul_darwin_zlib_tests PROPERTIES SKIP_RETURN_CODE 77)

            add_executable(xxemul_darwin_archive_tests tests/test_darwin_archive.c)
            target_compile_features(xxemul_darwin_archive_tests PRIVATE c_std_11)
            target_link_libraries(xxemul_darwin_archive_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
            add_test(NAME xxemul_darwin_archive_tests COMMAND xxemul_darwin_archive_tests)
            set_tests_properties(xxemul_darwin_archive_tests PROPERTIES SKIP_RETURN_CODE 77)
        endif()

        add_executable(xxemul_darwin_services_tests tests/test_darwin_services.c)
        target_compile_features(xxemul_darwin_services_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_services_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_services_tests COMMAND xxemul_darwin_services_tests)

        add_executable(xxemul_darwin_cli_tests tests/test_darwin_cli.c)
        target_compile_features(xxemul_darwin_cli_tests PRIVATE c_std_11)
        target_link_libraries(xxemul_darwin_cli_tests PRIVATE xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_darwin_cli_tests COMMAND xxemul_darwin_cli_tests)
    endif()

    add_executable(xxemul_upx_macos_tests tests/test_upx_macos.c)
    target_compile_features(xxemul_upx_macos_tests PRIVATE c_std_11)
    target_link_libraries(xxemul_upx_macos_tests PRIVATE xxemul::xxemul)
    if(EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/hello-macos-arm64.upx"
       AND EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/hello-macos-arm64")
        add_test(NAME xxemul_upx_macos_tests COMMAND xxemul_upx_macos_tests
            "${XXEMUL_UPX_FIXTURE_DIR}/hello-macos-arm64.upx"
            "${XXEMUL_UPX_FIXTURE_DIR}/hello-macos-arm64"
            "${XXEMUL_UPX_FIXTURE_DIR}")
    endif()
    add_executable(xxemul_upx_dos_tests tests/test_upx_dos.c)
    target_link_libraries(xxemul_upx_dos_tests PRIVATE
        xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
    if(EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-dos/upx.exe")
        add_test(NAME xxemul_upx_dos_tests COMMAND xxemul_upx_dos_tests
            "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-dos/upx.exe")
    else()
    add_test(NAME xxemul_upx_dos_tests COMMAND xxemul_upx_dos_tests)
    endif()
    set(XXEMUL_FASM_DOS_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/../XEmulator/FASM_DOS"
        CACHE PATH "Optional DOS FASM distribution for integration tests")
    if(EXISTS "${XXEMUL_FASM_DOS_DIR}/FASM.EXE"
        AND EXISTS "${XXEMUL_FASM_DOS_DIR}/EXAMPLES/COMDEMO/COMDEMO.ASM"
        AND EXISTS "${XXEMUL_FASM_DOS_DIR}/EXAMPLES/EXEDEMO/EXEDEMO.ASM")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fasm-dos-test")
        configure_file(
            "${XXEMUL_FASM_DOS_DIR}/EXAMPLES/COMDEMO/COMDEMO.ASM"
            "${CMAKE_CURRENT_BINARY_DIR}/fasm-dos-test/COMDEMO.ASM" COPYONLY)
        configure_file(
            "${XXEMUL_FASM_DOS_DIR}/EXAMPLES/EXEDEMO/EXEDEMO.ASM"
            "${CMAKE_CURRENT_BINARY_DIR}/fasm-dos-test/EXEDEMO.ASM" COPYONLY)
        add_executable(xxemul_fasm_dos_tests tests/test_fasm_dos.c)
        target_link_libraries(xxemul_fasm_dos_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_fasm_dos_tests COMMAND xxemul_fasm_dos_tests
            "${XXEMUL_FASM_DOS_DIR}/FASM.EXE"
            "${CMAKE_CURRENT_BINARY_DIR}/fasm-dos-test")
    endif()
    if(EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-win32/upx.exe"
        AND EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-win64/upx.exe")
        add_executable(xxemul_upx_windows_tests tests/test_upx_windows.c)
        target_include_directories(xxemul_upx_windows_tests PRIVATE src/platforms/windows)
        target_link_libraries(xxemul_upx_windows_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_upx_windows_tests COMMAND xxemul_upx_windows_tests
            "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-win32/upx.exe"
            "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-win64/upx.exe"
            "${XXEMUL_UPX_FIXTURE_DIR}")
    endif()
    if(EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-i386_linux/upx"
        AND EXISTS "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-amd64_linux/upx")
        add_executable(xxemul_upx_linux_tests tests/test_upx_linux.c)
        target_include_directories(xxemul_upx_linux_tests PRIVATE src)
        target_link_libraries(xxemul_upx_linux_tests PRIVATE
            xxemul::xxemul cdisasm::cdisasm xxfclib::xxfclib)
        add_test(NAME xxemul_upx_linux_tests COMMAND xxemul_upx_linux_tests
            "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-i386_linux/upx"
            "${XXEMUL_UPX_FIXTURE_DIR}/upx-5.2.1-amd64_linux/upx")
    endif()
    if(XXEMUL_BUILD_VIEWER)
        add_executable(xxemul_viewer_app_tests
            tests/test_viewer_app.c
            tools/xxemul_viewer_app.c)
        target_compile_features(xxemul_viewer_app_tests PRIVATE c_std_11)
        target_include_directories(xxemul_viewer_app_tests PRIVATE tools)
        target_link_libraries(xxemul_viewer_app_tests PRIVATE xxemul::xxemul)
        add_test(NAME xxemul_viewer_app_tests COMMAND xxemul_viewer_app_tests)
    endif()
endif()

# Local-only Radare2 corpus. Release source packages may omit private_tests,
# and embedded consumers should opt in explicitly from their integration tree.
if(XXEMUL_BUILD_TESTS AND BUILD_TESTING AND XXEMUL_ENABLE_DOTNET)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/xxemul_dotnet_tests.cmake")
    xxemul_add_dotnet_tests()
endif()

if(PROJECT_IS_TOP_LEVEL AND XXEMUL_BUILD_TESTS AND BUILD_TESTING AND XXEMUL_ENABLE_ARM AND XXEMUL_ENABLE_X86 AND
   IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/private_tests")
    add_subdirectory(private_tests)
endif()

install(TARGETS xxemul
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
if(TARGET xxemul_cpm)
    install(TARGETS xxemul_cpm ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
if(TARGET xxemul_viewer)
    install(TARGETS xxemul_viewer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(DIRECTORY include/xxemul DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h" PATTERN "*conflicted copy*" EXCLUDE PATTERN "xxemul_config.h" EXCLUDE)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/xxemul/xxemul_config.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xxemul")
